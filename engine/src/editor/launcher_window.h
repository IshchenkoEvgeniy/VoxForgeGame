#pragma once

#include "core/types.h"
#include "ui/ui.h"

#include <string>
#include <vector>

struct VfEngine;

namespace vf::editor {

// The window of --launcher: a card per item, the output of the chosen one beside them. Everything it
// does is a launcher.* command (docs/architecture/11-voxel-editor.md, "Лаунчер").
class LauncherWindow {
  public:
    bool init(VfEngine& e, std::string* error);
    void frame(VfEngine& e);
    void shutdown() { m_ui.shutdown(); }
    render::Overlay overlay() { return m_ui.overlay(); }

    void draw(VfEngine& e); // between begin_frame and end_frame

  private:
    friend struct LauncherTestAccess;
    const char* tr(const char* s) { return m_ui.i18n().tr(s); }
    void card(VfEngine& e, usize item, f32 width, f32 height);
    void output(VfEngine& e);
    void call(VfEngine& e, const char* command, const std::string& id, bool force = false);

    ui::Ui m_ui;
    usize m_shown = ~usize{0}; // whose output
    std::vector<std::string> m_lines;
    u64 m_read_ns = 0;
    std::vector<u8> m_states; // to notice what failed
    std::string m_error;
};

} // namespace vf::editor
