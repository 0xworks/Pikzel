#include "Pikzel/Scripting/ScriptHost.h"

#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Scripting/ScriptApi.h"

#include <coreclr_delegates.h>
#include <hostfxr.h>
#include <nethost.h>

#ifdef _WIN32
   #include <Windows.h>
#else
   #include <dlfcn.h>
#endif

#include <algorithm>
#include <cfenv>
#include <format>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

// hostfxr's strings are char_t: wchar_t (UTF-16) on Windows, where std::filesystem::path also
// holds wchar_t, and char (UTF-8) elsewhere. path::c_str() is therefore always a char_t string.
#ifdef _WIN32
   #define PKZL_HOST_TEXT(text) L##text
#else
   #define PKZL_HOST_TEXT(text) text
#endif

namespace Pikzel {

namespace {

constexpr std::string_view AssemblyName = "Pikzel.Managed";

// hostfxr's status codes, from host_error_codes.h in dotnet/runtime (documented in
// docs/design/features/host-error-codes.md there). hostfxr returns them as int32_t, and the .NET
// 10 app host pack does not include that header, so the codes are listed here to turn a bare
// number into something a person can act on.
//
// load_assembly_and_get_function_pointer is different: it returns the HRESULT of the managed
// exception that stopped it, so the most likely of those are listed too.
std::string_view
GetHostErrorName(const int32_t code) {
   switch (static_cast<uint32_t>(code)) {
      case 0x00000000:
         return "Success";
      case 0x00000001:
         return "Success_HostAlreadyInitialized";
      case 0x00000002:
         return "Success_DifferentRuntimeProperties";
      case 0x80008081:
         return "InvalidArgFailure: one or more arguments are invalid";
      case 0x80008082:
         return "CoreHostLibLoadFailure: failed to load a hosting component";
      case 0x80008083:
         return "CoreHostLibMissingFailure: one of the hosting components is missing";
      case 0x80008084:
         return "CoreHostEntryPointFailure: one of the hosting components is missing a required entry point";
      case 0x80008085:
         return "CurrentHostFindFailure: could not determine the .NET installation location";
      case 0x80008087:
         return "CoreClrResolveFailure: the coreclr library could not be found";
      case 0x80008088:
         return "CoreClrBindFailure: failed to load the coreclr library";
      case 0x80008089:
         return "CoreClrInitFailure: the runtime failed to initialise";
      case 0x8000808b:
         return "ResolverInitFailure: initialising the dependency resolver failed";
      case 0x8000808c:
         return "ResolverResolveFailure: resolving dependencies failed (check the .deps.json file)";
      case 0x8000808e:
         return "LibHostInitFailure: initialising hostpolicy failed";
      case 0x80008092:
         return "LibHostInvalidArgs: arguments to hostpolicy are invalid";
      case 0x80008093:
         return "InvalidConfigFile: the .runtimeconfig.json file is missing or invalid";
      case 0x80008096:
         return "FrameworkMissingFailure: no compatible .NET runtime is installed (Pikzel needs .NET 10 or later)";
      case 0x80008097:
         return "HostApiFailed: a hosting call failed";
      case 0x80008098:
         return "HostApiBufferTooSmall: a buffer passed to a hosting call is too small";
      case 0x8000809c:
         return "FrameworkCompatFailure: incompatible references to the same framework";
      case 0x800080a1:
         return "LibHostDuplicateProperty: the .runtimeconfig.json sets a property the host also sets";
      case 0x800080a2:
         return "HostApiUnsupportedVersion: the installed hosting layer is too old for this call";
      case 0x800080a3:
         return "HostInvalidState: the host is in a state that does not allow this call";
      case 0x800080a5:
         return "HostIncompatibleConfig: the runtime is already running with an incompatible configuration";
      case 0x800080a6:
         return "HostApiUnsupportedScenario: the hosting call is not supported in this scenario";
      case 0x800080a7:
         return "HostFeatureDisabled: a requested hosting feature is disabled";
      // HRESULTs of managed exceptions, from load_assembly_and_get_function_pointer.
      case 0x80070002:
         return "FileNotFoundException: the assembly, or one it depends on, was not found";
      case 0x80131522:
         return "TypeLoadException: the type was not found in the assembly";
      case 0x80131513:
         return "MissingMethodException: the method was not found, or it is not marked [UnmanagedCallersOnly]";
      case 0x8007000b:
         return "BadImageFormatException: the file is not a .NET assembly for this platform";
      default:
         return "unknown error";
   }
}


std::string
DescribeHostError(const int32_t code) {
   return std::format("0x{:08x} {}", static_cast<uint32_t>(code), GetHostErrorName(code));
}


// hostfxr reports why it failed in messages (such as which runtime versions it found) as well as
// in its return codes. By default it prints them to stderr; this sends them to the engine's log
// instead, where the editor's console shows them. It takes no user data, so it can only use
// process-wide services, which logging deliberately is.
void HOSTFXR_CALLTYPE
LogHostMessage(const char_t* message) {
   PKZL_CORE_LOG_ERROR(".NET host: {}", Filesystem::ToUtf8(std::filesystem::path(message)));
}


// The hostfxr library loaded, and the functions the engine uses.
struct Hostfxr {
   std::filesystem::path path;
   hostfxr_initialize_for_runtime_config_fn initializeForRuntimeConfig = nullptr;
   hostfxr_get_runtime_delegate_fn getRuntimeDelegate = nullptr;
   hostfxr_resolve_frameworks_for_runtime_config_fn resolveFrameworks = nullptr;
   hostfxr_close_fn close = nullptr;
   hostfxr_set_error_writer_fn setErrorWriter = nullptr;
};


void*
GetExport(void* library, const char* name) {
#ifdef _WIN32
   void* function = reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(library), name));
#else
   void* function = dlsym(library, name);
#endif
   if (!function) {
      throw std::runtime_error(std::format("The .NET hosting library hostfxr does not export {}. The installed .NET is too old: Pikzel needs .NET 10 or later.", name));
   }
   return function;
}


// Finds .NET's hostfxr library with nethost, and loads it: the newest under dotnetRoot's
// host/fxr if a private copy is given, otherwise the installed one's.
//
// The library is never unloaded. It, and the runtime it starts, stay loaded until the process
// exits: CoreCLR does not support being shut down and started again in one process.
Hostfxr
LoadHostfxr(const std::filesystem::path& dotnetRoot) {
   // Without a root, get_hostfxr_path looks in the DOTNET_ROOT environment variable, then the
   // default install location (and on Windows, the location recorded in the registry by the
   // installer). With one, it looks only there.
   get_hostfxr_parameters parameters{.size = sizeof(get_hostfxr_parameters), .assembly_path = nullptr, .dotnet_root = dotnetRoot.c_str()};
   const get_hostfxr_parameters* parametersOrNull = dotnetRoot.empty() ? nullptr : &parameters;
   std::vector<char_t> path(512);
   size_t size = path.size();
   int32_t result = get_hostfxr_path(path.data(), &size, parametersOrNull);
   if (static_cast<uint32_t>(result) == 0x80008098) { // HostApiBufferTooSmall: size is now the length needed
      path.resize(size);
      result = get_hostfxr_path(path.data(), &size, parametersOrNull);
   }
   if (result != 0) {
      if (!dotnetRoot.empty()) {
         throw std::runtime_error(std::format("The .NET runtime in {} was not found ({}): it should hold host/fxr/<version>/ and shared/Microsoft.NETCore.App/<version>/", Filesystem::ToUtf8(dotnetRoot), DescribeHostError(result)));
      }
      throw std::runtime_error(std::format("The .NET runtime was not found ({}). C# scripting needs .NET 10 or later: install it from https://dotnet.microsoft.com/download, or set DOTNET_ROOT to its location.", DescribeHostError(result)));
   }
   const std::filesystem::path hostfxrPath(path.data());

#ifdef _WIN32
   void* library = LoadLibraryW(hostfxrPath.c_str());
#else
   void* library = dlopen(hostfxrPath.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
   if (!library) {
      throw std::runtime_error(std::format("Failed to load the .NET hosting library {}", Filesystem::ToUtf8(hostfxrPath)));
   }
   PKZL_CORE_LOG_DEBUG("Loaded {}", Filesystem::ToUtf8(hostfxrPath));

   return {
      .path = hostfxrPath,
      .initializeForRuntimeConfig = reinterpret_cast<hostfxr_initialize_for_runtime_config_fn>(GetExport(library, "hostfxr_initialize_for_runtime_config")),
      .getRuntimeDelegate = reinterpret_cast<hostfxr_get_runtime_delegate_fn>(GetExport(library, "hostfxr_get_runtime_delegate")),
      .resolveFrameworks = reinterpret_cast<hostfxr_resolve_frameworks_for_runtime_config_fn>(GetExport(library, "hostfxr_resolve_frameworks_for_runtime_config")),
      .close = reinterpret_cast<hostfxr_close_fn>(GetExport(library, "hostfxr_close")),
      .setErrorWriter = reinterpret_cast<hostfxr_set_error_writer_fn>(GetExport(library, "hostfxr_set_error_writer")),
   };
}


// Sends hostfxr's error messages to the log while it exists. hostfxr's error writer is set per
// thread, so this affects only calls made on the thread that creates it.
class HostErrorWriterScope {
public:
   explicit HostErrorWriterScope(const Hostfxr& hostfxr)
   : m_Hostfxr(hostfxr)
   , m_Previous(hostfxr.setErrorWriter(&LogHostMessage)) {}

   ~HostErrorWriterScope() {
      m_Hostfxr.setErrorWriter(m_Previous);
   }

   HostErrorWriterScope(const HostErrorWriterScope&) = delete;
   HostErrorWriterScope& operator=(const HostErrorWriterScope&) = delete;

private:
   const Hostfxr& m_Hostfxr;
   hostfxr_error_writer_fn m_Previous;
};


// Restores the thread's floating-point environment (rounding mode, flush-to-zero, exception masks)
// when it goes out of scope.
//
// Starting the .NET runtime resets the calling thread's rounding mode to round-to-nearest: with
// .NET 10 on x64, MXCSR's rounding bits are cleared by hostfxr_initialize_for_runtime_config,
// though flush-to-zero and denormals-are-zero are left alone. A game that sets its own rounding
// mode would silently lose it. Calls into managed code once the runtime is running leave the
// environment as they find it, so only starting the runtime is guarded, not every call (as some
// hosts do). The scripting tests check both, so a runtime that behaves differently is noticed.
class FloatingPointEnvironmentScope {
public:
   FloatingPointEnvironmentScope() {
      std::fegetenv(&m_Environment);
   }

   ~FloatingPointEnvironmentScope() {
      std::fesetenv(&m_Environment);
   }

   FloatingPointEnvironmentScope(const FloatingPointEnvironmentScope&) = delete;
   FloatingPointEnvironmentScope& operator=(const FloatingPointEnvironmentScope&) = delete;

private:
   std::fenv_t m_Environment = {};
};


// Pikzel.Managed.dll and its runtimeconfig.json, in the settings' directory.
struct ManagedAssemblyFiles {
   std::filesystem::path assembly;
   std::filesystem::path runtimeConfig;
};


ManagedAssemblyFiles
FindManagedAssembly(const ScriptHostSettings& settings) {
   const auto directory = settings.assemblyDirectory.empty() ? Filesystem::GetExecutableDirectory() / "Managed" : settings.assemblyDirectory;
   const ManagedAssemblyFiles files{
      .assembly = directory / std::format("{}.dll", AssemblyName),
      .runtimeConfig = directory / std::format("{}.runtimeconfig.json", AssemblyName),
   };
   // hostfxr would report these too, but as a generic file-not-found code.
   for (const auto& path : {files.assembly, files.runtimeConfig}) {
      if (!std::filesystem::exists(path)) {
         throw std::runtime_error(std::format("The managed assembly file {} was not found. It is built with the engine (the PikzelManaged target).", Filesystem::ToUtf8(path)));
      }
   }
   return files;
}


// Makes a host context for the configuration in runtimeConfigPath: resolves the framework it asks
// for and works out the runtime's properties, but does not start the runtime yet. If the runtime
// is already running, the context joins it instead. The caller closes the context.
//
// With a private copy of .NET, hostfxr is told its root, so that it looks for frameworks there
// rather than where it would for an installed .NET.
hostfxr_handle
InitializeHostContext(const Hostfxr& hostfxr, const std::filesystem::path& runtimeConfigPath, const std::filesystem::path& dotnetRoot) {
   const hostfxr_initialize_parameters parameters{.size = sizeof(hostfxr_initialize_parameters), .host_path = nullptr, .dotnet_root = dotnetRoot.c_str()};
   hostfxr_handle context = nullptr;
   const int32_t result = hostfxr.initializeForRuntimeConfig(runtimeConfigPath.c_str(), dotnetRoot.empty() ? nullptr : &parameters, &context);

   // Success_HostAlreadyInitialized and Success_DifferentRuntimeProperties are successes: the
   // runtime was already started, by an earlier ScriptHost, and this context joins it. The second
   // means the configuration asked for properties the running runtime does not have, which only
   // happens if the runtimeconfig.json changed while the program ran.
   if (result < 0 || !context) {
      if (context) {
         hostfxr.close(context);
      }
      throw std::runtime_error(std::format("Failed to start the .NET runtime with {} ({})", Filesystem::ToUtf8(runtimeConfigPath), DescribeHostError(result)));
   }
   if (static_cast<uint32_t>(result) == 0x00000002) {
      PKZL_CORE_LOG_WARN("The .NET runtime is already running with different properties from {}", Filesystem::ToUtf8(runtimeConfigPath));
   }
   return context;
}


// Starts the runtime (or joins it, if it is already running) with the configuration in
// runtimeConfigPath, and returns its function for loading assemblies.
load_assembly_and_get_function_pointer_fn
GetLoadAssemblyFunction(const Hostfxr& hostfxr, const std::filesystem::path& runtimeConfigPath, const std::filesystem::path& dotnetRoot) {
   const hostfxr_handle context = InitializeHostContext(hostfxr, runtimeConfigPath, dotnetRoot);

   void* loadAssembly = nullptr;
   const int32_t delegateResult = hostfxr.getRuntimeDelegate(context, hdt_load_assembly_and_get_function_pointer, &loadAssembly);

   // The context is only needed to get the delegate; closing it leaves the runtime running.
   hostfxr.close(context);

   if (delegateResult != 0 || !loadAssembly) {
      throw std::runtime_error(std::format("Failed to get the .NET runtime's assembly loader ({})", DescribeHostError(delegateResult)));
   }
   return reinterpret_cast<load_assembly_and_get_function_pointer_fn>(loadAssembly);
}


// The engine functions given to managed code (NativeApi in ScriptInterop.h).
//
// Managed code calls these through delegate* unmanaged function pointers, so they must not let an
// exception escape: unwinding through managed frames terminates the process. Each one catches
// everything.

void
LogFromManaged(const ScriptLogLevel level, const char* message, const int32_t length) {
   try {
      if (length < 0 || (!message && length > 0)) {
         PKZL_CORE_LOG_ERROR("Managed code logged a message with an invalid length ({})", length);
         return;
      }
      const std::string_view text(message, static_cast<size_t>(length));
      switch (level) {
         case ScriptLogLevel::Info:
            PKZL_LOG_INFO("{}", text);
            break;
         case ScriptLogLevel::Warning:
            PKZL_LOG_WARN("{}", text);
            break;
         case ScriptLogLevel::Error:
            PKZL_LOG_ERROR("{}", text);
            break;
         default:
            PKZL_LOG_ERROR("{}", text);
            break;
      }
   } catch (...) {
      // Nothing can be reported: logging is what failed.
   }
}


int32_t
Multiply(const int32_t a, const int32_t b) {
   // Wraps on overflow, as C# does, rather than being undefined behaviour.
   return static_cast<int32_t>(static_cast<uint32_t>(a) * static_cast<uint32_t>(b));
}


NativeApi
MakeNativeFunctions() {
   NativeApi api = {
      .log = &LogFromManaged,
      .multiply = &Multiply,
   };
   SetScriptApiFunctions(api);
   SetScriptPhysicsApiFunctions(api);
   SetScriptComponentApiFunctions(api);
   SetScriptSkeletonApiFunctions(api);
   SetScriptUiApiFunctions(api);
   return api;
}


const NativeApi NativeFunctions = MakeNativeFunctions();


// Collects the classes getScriptClasses reports, each with the description of its fields (see
// ScriptClassReceiver).
void
ReceiveScriptClass(void* receiver, const char* className, const int32_t length, const char* fields, const int32_t fieldsLength) {
   try {
      if (length < 0 || (!className && length > 0) || fieldsLength < 0 || (!fields && fieldsLength > 0)) {
         return;
      }
      auto& classes = *static_cast<std::vector<ScriptClassDescription>*>(receiver);
      classes.push_back(ParseScriptClassDescription(std::string(className, static_cast<size_t>(length)), std::string_view(fields, static_cast<size_t>(fieldsLength))));
   } catch (...) {
      // Out of memory: the class is left out of the list.
   }
}


// Keeps the text managed code passes to a ScriptTextReceiver.
void
ReceiveText(void* receiver, const char* text, const int32_t length) {
   try {
      if (length < 0 || (!text && length > 0)) {
         return;
      }
      static_cast<std::optional<std::string>*>(receiver)->emplace(text, static_cast<size_t>(length));
   } catch (...) {
      // Out of memory: nothing is received.
   }
}


int32_t
ToLength(const size_t size) {
   PKZL_CORE_ASSERT(size <= static_cast<size_t>(std::numeric_limits<int32_t>::max()), "too long to pass to managed code");
   return static_cast<int32_t>(size);
}


int32_t
ToLength(const std::string_view text) {
   return ToLength(text.size());
}

}


DotnetRuntimeFiles
FindDotnetRuntime(const ScriptHostSettings& settings) {
   const ManagedAssemblyFiles files = FindManagedAssembly(settings);
   const Hostfxr hostfxr = LoadHostfxr(settings.dotnetRoot);
   const HostErrorWriterScope errorWriter(hostfxr);

   // hostfxr is at <root>/host/fxr/<version>/, and the root is where it looks for frameworks
   // (unless it is given another, which it is only for a private copy, and that is the same root).
   DotnetRuntimeFiles runtime{
      .dotnetRoot = settings.dotnetRoot.empty() ? hostfxr.path.parent_path().parent_path().parent_path().parent_path() : settings.dotnetRoot,
      .hostfxr = hostfxr.path,
   };

   // Resolves the frameworks the runtimeconfig.json asks for, as starting the runtime would, but
   // only reports them. Pikzel.Managed asks for one: Microsoft.NETCore.App.
   struct Resolution {
      std::filesystem::path framework;
      std::string unresolved;
   } resolution;
   const auto collect = [](const hostfxr_resolve_frameworks_result* result, void* context) {
      auto& resolution = *static_cast<Resolution*>(context);
      for (size_t i = 0; i < result->resolved_count; ++i) {
         const hostfxr_framework_result& framework = result->resolved_frameworks[i];
         if (std::filesystem::path(framework.name) == std::filesystem::path(PKZL_HOST_TEXT("Microsoft.NETCore.App"))) {
            resolution.framework = framework.resolved_path;
         }
      }
      for (size_t i = 0; i < result->unresolved_count; ++i) {
         const hostfxr_framework_result& framework = result->unresolved_frameworks[i];
         resolution.unresolved += std::format("{}{} {}", resolution.unresolved.empty() ? "" : ", ", Filesystem::ToUtf8(framework.name), Filesystem::ToUtf8(framework.requested_version));
      }
   };
   const hostfxr_initialize_parameters parameters{.size = sizeof(hostfxr_initialize_parameters), .host_path = nullptr, .dotnet_root = settings.dotnetRoot.c_str()};
   const int32_t result = hostfxr.resolveFrameworks(files.runtimeConfig.c_str(), settings.dotnetRoot.empty() ? nullptr : &parameters, collect, &resolution);
   if (result != 0 || !resolution.unresolved.empty()) {
      std::string reason = result != 0 ? std::string(DescribeHostError(result)) : std::string();
      if (!resolution.unresolved.empty()) {
         reason += std::format("{}missing {}", reason.empty() ? "" : "; ", resolution.unresolved);
      }
      throw std::runtime_error(std::format("No .NET runtime in {} will run {} ({})", Filesystem::ToUtf8(runtime.dotnetRoot), Filesystem::ToUtf8(files.runtimeConfig), reason));
   }
   if (resolution.framework.empty()) {
      throw std::runtime_error(std::format("{} does not ask for the Microsoft.NETCore.App framework", Filesystem::ToUtf8(files.runtimeConfig)));
   }
   // Canonical, so that a package can place each under the root by its path relative to it.
   runtime.dotnetRoot = std::filesystem::weakly_canonical(runtime.dotnetRoot);
   runtime.hostfxr = std::filesystem::weakly_canonical(runtime.hostfxr);
   runtime.framework = std::filesystem::weakly_canonical(resolution.framework);
   return runtime;
}


ScriptHost::ScriptHost(const ScriptHostSettings& settings)
: m_OwnerThread(std::this_thread::get_id()) {
   const ManagedAssemblyFiles files = FindManagedAssembly(settings);
   const std::filesystem::path& assemblyPath = files.assembly;

   const FloatingPointEnvironmentScope floatingPointEnvironment;
   const Hostfxr hostfxr = LoadHostfxr(settings.dotnetRoot);
   const HostErrorWriterScope errorWriter(hostfxr);
   const auto loadAssembly = GetLoadAssemblyFunction(hostfxr, files.runtimeConfig, settings.dotnetRoot);

   // Loads the assembly (into its own AssemblyLoadContext, the first time) and gets a pointer to
   // its Initialize method. UNMANAGEDCALLERSONLY_METHOD says the method is marked
   // [UnmanagedCallersOnly], so it can be called directly, with no delegate type to describe its
   // signature.
   const auto typeName = std::format("Pikzel.Interop.Bootstrap, {}", AssemblyName);
   const std::filesystem::path hostTypeName(typeName); // to char_t
   void* initializeFunction = nullptr;
   const int32_t loadResult = loadAssembly(assemblyPath.c_str(), hostTypeName.c_str(), PKZL_HOST_TEXT("Initialize"), UNMANAGEDCALLERSONLY_METHOD, nullptr, &initializeFunction);
   if (loadResult != 0 || !initializeFunction) {
      throw std::runtime_error(std::format("Failed to load {}.Initialize from {} ({})", typeName, Filesystem::ToUtf8(assemblyPath), DescribeHostError(loadResult)));
   }
   const auto initialize = reinterpret_cast<ManagedInitializeFn>(initializeFunction);

   const InteropLayout layout;
   const ScriptResult result = initialize(&layout, &NativeFunctions, &m_ManagedApi);
   if (result == ScriptResult::LayoutMismatch) {
      throw std::runtime_error(std::format("{} does not match the engine: its interop tables differ from ScriptInterop.h", AssemblyName));
   }
   if (result != ScriptResult::Success) {
      throw std::runtime_error(std::format("{} failed to initialise (see the log for its exception)", AssemblyName));
   }

   // The components the generated wrappers know, by name. The script system checks them against
   // the registry it is given (see ScriptComponents.h).
   std::optional<std::string> table;
   if (m_ManagedApi.getComponentTable(&table, &ReceiveText) != ScriptResult::Success || !table) {
      throw std::runtime_error(std::format("{} did not list its component wrappers (see the log for its exception)", AssemblyName));
   }
   std::optional<std::vector<ScriptComponentName>> components = ParseScriptComponentTable(*table);
   if (!components) {
      throw std::runtime_error(std::format("{} listed its component wrappers in a form the engine does not read", AssemblyName));
   }
   m_ComponentTable = std::move(*components);

   PKZL_CORE_LOG_INFO("Scripting started: {}", Filesystem::ToUtf8(assemblyPath));
}


ScriptHost::~ScriptHost() {
   AssertOwnerThread();
   if (m_ManagedApi.shutdown && m_ManagedApi.shutdown() != ScriptResult::Success) {
      PKZL_CORE_LOG_ERROR("{} failed to shut down cleanly", AssemblyName);
   }
}


std::optional<int32_t>
ScriptHost::Add(const int32_t a, const int32_t b) {
   AssertOwnerThread();
   int32_t result = 0;
   if (m_ManagedApi.add(a, b, &result) != ScriptResult::Success) {
      return std::nullopt;
   }
   return result;
}


std::optional<int32_t>
ScriptHost::MultiplyThroughNative(const int32_t a, const int32_t b) {
   AssertOwnerThread();
   int32_t result = 0;
   if (m_ManagedApi.multiplyThroughNative(a, b, &result) != ScriptResult::Success) {
      return std::nullopt;
   }
   return result;
}


bool
ScriptHost::Log(const ScriptLogLevel level, const std::string_view message) {
   AssertOwnerThread();
   return m_ManagedApi.log(level, message.data(), ToLength(message)) == ScriptResult::Success;
}


bool
ScriptHost::ThrowException(const std::string_view message) {
   AssertOwnerThread();
   return m_ManagedApi.throwException(message.data(), ToLength(message)) == ScriptResult::Success;
}


bool
ScriptHost::LoadGameAssembly(const std::filesystem::path& path) {
   return LoadGameAssembly(path, nullptr, {}).has_value();
}


std::optional<ScriptLoadResult>
ScriptHost::LoadGameAssembly(const std::filesystem::path& path, ScriptContext* context, const std::span<const ScriptCreate> instances) {
   AssertOwnerThread();
   const std::string utf8Path = Filesystem::ToUtf8(path);
   const ScriptLoad load{
      .context = context,
      .path = utf8Path.data(),
      .instances = instances.data(),
      .pathLength = ToLength(utf8Path),
      .instanceCount = ToLength(instances.size()),
   };
   ScriptLoadResult result;
   if (m_ManagedApi.loadGameAssembly(&load, &result) != ScriptResult::Success) {
      return std::nullopt;
   }
   std::vector<ScriptClassDescription> classes;
   if (m_ManagedApi.getScriptClasses(&classes, &ReceiveScriptClass) != ScriptResult::Success) {
      // The assembly is loaded, but its classes cannot be listed: none can be chosen.
      m_ScriptClasses.clear();
      m_ScriptClassDescriptions.clear();
      return std::nullopt;
   }
   std::ranges::sort(classes, {}, &ScriptClassDescription::name);
   m_ScriptClassDescriptions = std::move(classes);
   m_ScriptClasses.clear();
   for (const ScriptClassDescription& description : m_ScriptClassDescriptions) {
      m_ScriptClasses.push_back(description.name);
   }
   PKZL_CORE_LOG_INFO("Loaded game scripts from {}: {} script classes", utf8Path, m_ScriptClasses.size());
   return result;
}


const std::vector<std::string>&
ScriptHost::GetScriptClasses() const {
   return m_ScriptClasses;
}


const std::vector<ScriptComponentName>&
ScriptHost::GetComponentTable() const {
   return m_ComponentTable;
}


const std::vector<ScriptClassDescription>&
ScriptHost::GetScriptClassDescriptions() const {
   return m_ScriptClassDescriptions;
}


const ScriptClassDescription*
ScriptHost::FindScriptClass(const std::string_view className) const {
   const auto found = std::ranges::lower_bound(m_ScriptClassDescriptions, className, {}, &ScriptClassDescription::name);
   return found != m_ScriptClassDescriptions.end() && found->name == className ? &*found : nullptr;
}


bool
ScriptHost::UpdateScripts(const ScriptUpdate& update) {
   AssertOwnerThread();
   return m_ManagedApi.updateScripts(&update) == ScriptResult::Success;
}


bool
ScriptHost::DeliverEvents(const ScriptEvents& events) {
   AssertOwnerThread();
   return m_ManagedApi.deliverEvents(&events) == ScriptResult::Success;
}


std::optional<std::string>
ScriptHost::GetScriptFields(ScriptContext& context, const uint64_t entity) {
   AssertOwnerThread();
   std::optional<std::string> fields;
   if (m_ManagedApi.getScriptFields(&context, entity, &fields, &ReceiveText) != ScriptResult::Success) {
      return std::nullopt;
   }
   return fields;
}


bool
ScriptHost::SetScriptField(ScriptContext& context, const uint64_t entity, const std::string_view name, const std::string_view value) {
   AssertOwnerThread();
   int32_t isSet = 0;
   if (m_ManagedApi.setScriptField(&context, entity, name.data(), ToLength(name), value.data(), ToLength(value), &isSet) != ScriptResult::Success) {
      return false;
   }
   return isSet != 0;
}


bool
ScriptHost::SetSaveDirectory(const std::filesystem::path& directory) {
   AssertOwnerThread();
   const std::string utf8Path = Filesystem::ToUtf8(directory);
   return m_ManagedApi.setSaveDirectory(utf8Path.data(), ToLength(utf8Path)) == ScriptResult::Success;
}


void
ScriptHost::AssertOwnerThread() const {
   PKZL_CORE_ASSERT(std::this_thread::get_id() == m_OwnerThread, "ScriptHost used from a thread other than the one that created it");
}

}
