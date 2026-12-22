#pragma once
#include <vector>

#include "McpEditorTools.h"

namespace Nox::Mcp
{
    // Tests of the editor's own windows: find_ui (what is on screen, with its place) and ui_input (pointer, keys, text, as events of the
    // editor's windows -- the real mouse stays where it is). Only in an editor started with --ui-automation, and Execute access: a
    // client that can press the editor's buttons can do everything the person at it can.
    std::vector<NoxMcp::Tool> CreateUITools(const EditorContext& context);
}
