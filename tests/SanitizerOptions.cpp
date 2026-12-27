// Settings for the sanitizers' reports (see cmake/CompilerOptions.cmake). The sanitizers' libraries call
// these functions, by name, as the test program starts. They are compiled in, rather than given in
// environment variables, so that the tests behave the same whether run by ctest, a debugger or by hand.

extern "C" {

// Without this, a report of undefined behaviour gives only the line it happened on, not the callers.
const char*
__ubsan_default_options() {
   return "print_stacktrace=1";
}


// Leaks not to report, by the module or function in the stack trace of the allocation.
//
// CoreCLR, the .NET runtime that scripts run in, cannot be unloaded: it lives until the process ends,
// and leaves what it allocated for the operating system to free. Nothing the engine does could free
// it. The match is with any function in the stack trace, so a leak by engine code that a script calls
// may go unreported too, but every other leak in the scripting tests still is.
const char*
__lsan_default_suppressions() {
   return "leak:libcoreclr.so\n";
}


// Replaces the C library's dlclose with one that leaves the library loaded. Leaks are looked for as the
// program ends, by when the Vulkan loader has unloaded the graphics driver. Memory that only the
// driver's own global variables point to would then look leaked, as it does with Mesa's, and the stack
// traces could not name the driver's functions.
int
dlclose(void* /*handle*/) {
   return 0;
}

}
