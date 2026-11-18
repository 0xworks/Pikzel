#pragma once

#include "PikzelEd/CodeEditor.h"
#include "PikzelEd/Panels/Panel.h"

#include <functional>
#include <memory>

namespace Pikzel {

// Shows the messages logged to the app logger (PKZL_LOG_INFO and friends), colored by level.
//
// The panel adds a sink to the app logger when it is created and removes it when destroyed.
// A sink is spdlog's destination for log messages; the console already writes to standard
// output through one, and this one keeps the most recent messages in memory for the panel to
// draw. Messages logged before the panel exists are not shown.
//
// Messages can be logged from any thread, while the panel draws on the main thread, so the
// sink guards its messages with a mutex.
//
// A message that starts with a place in a source file, as compilers write their errors and
// warnings (the C# compiler, through dotnet build, writes "X:\Game\Scripts\Spinner.cs(12,7):
// error CS1002: ; expected"), can be clicked to open the file there: the panel reports it to
// onOpen, which opens it in the code editor (see CodeEditor.h).
class ConsolePanel final : public Panel {
public:
   using OpenCallback = std::function<void(const SourceLocation&)>;

   explicit ConsolePanel(OpenCallback onOpen);
   ~ConsolePanel() override;

protected:
   void OnImGui(EditorContext& context) override;

private:
   class Sink;

   // Shared because the logger holds the sink too (spdlog's sinks are shared_ptrs), though
   // only until this panel removes it.
   std::shared_ptr<Sink> m_Sink;
   OpenCallback m_OnOpen;
};

}
