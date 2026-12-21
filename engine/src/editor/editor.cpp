#include <meridian/editor/editor.h>

#include <imgui_internal.h> // DockBuilder*, BeginViewportSideBar (docking branch)

#include <cmath>

namespace meridian::editor {

void Editor::addPanel(Panel panel) { panels_.push_back(std::move(panel)); }

bool Editor::togglePanel(std::string_view title) {
  for (Panel &panel : panels_) {
    if (panel.title == title && !panel.ownsWindow) {
      panel.open = !panel.open;
      return true;
    }
  }
  return false;
}

void Editor::addMenu(std::string name, std::function<void()> items) {
  menus_.emplace_back(std::move(name), std::move(items));
}

void Editor::buildLayout(unsigned int dockspace) {
  const ImGuiViewport *viewport = ImGui::GetMainViewport();
  ImGui::DockBuilderRemoveNode(dockspace);
  ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
  ImGui::DockBuilderSetNodeSize(dockspace, viewport->WorkSize);
  ImGuiID centre = dockspace;
  const ImGuiID left = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Left, 0.22f, nullptr, &centre);
  const ImGuiID right =
      ImGui::DockBuilderSplitNode(centre, ImGuiDir_Right, 0.26f, nullptr, &centre);
  const ImGuiID bottom =
      ImGui::DockBuilderSplitNode(centre, ImGuiDir_Down, 0.28f, nullptr, &centre);
  for (const Panel &panel : panels_) {
    switch (panel.dock) {
    case Dock::Left:
      ImGui::DockBuilderDockWindow(panel.title.c_str(), left);
      break;
    case Dock::Right:
      ImGui::DockBuilderDockWindow(panel.title.c_str(), right);
      break;
    case Dock::Bottom:
      ImGui::DockBuilderDockWindow(panel.title.c_str(), bottom);
      break;
    case Dock::Floating:
      break;
    }
  }
  ImGui::DockBuilderFinish(dockspace);
  layoutBuilt_ = true;
}

void Editor::draw() {
  // Main menu bar.
  if (ImGui::BeginMainMenuBar()) {
    if (ImGui::BeginMenu("File")) {
      if (fileMenu_) {
        fileMenu_();
        ImGui::Separator();
      }
      if (ImGui::MenuItem("Quit", "Esc") && quit_) {
        quit_();
      }
      ImGui::EndMenu();
    }
    for (auto &[name, items] : menus_) {
      if (ImGui::BeginMenu(name.c_str())) {
        items();
        ImGui::EndMenu();
      }
    }
    if (ImGui::BeginMenu("Window")) {
      for (Panel &panel : panels_) {
        bool open = panel.ownsWindow ? (panel.isOpen && panel.isOpen()) : panel.open;
        if (ImGui::MenuItem(panel.title.substr(0, panel.title.find("###")).c_str(), nullptr,
                            &open)) {
          if (panel.ownsWindow) {
            if (panel.setOpen) {
              panel.setOpen(open);
            }
          } else {
            panel.open = open;
          }
        }
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Reset layout")) {
        resetLayout();
      }
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
      ImGui::MenuItem("Controls", nullptr, &showControls_);
      ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
  }

  ImGuiViewport *viewport = ImGui::GetMainViewport();
  const float barHeight = ImGui::GetFrameHeight() + ImGui::GetStyle().WindowPadding.y * 2.0f;
  const ImGuiWindowFlags barFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings;
  if (toolbar_ && ImGui::BeginViewportSideBar("##toolbar", viewport, ImGuiDir_Up, barHeight,
                                              barFlags)) {
    toolbar_();
  }
  if (toolbar_) {
    ImGui::End();
  }
  if (status_ && ImGui::BeginViewportSideBar("##status", viewport, ImGuiDir_Down,
                                             ImGui::GetFrameHeight(), barFlags)) {
    status_();
  }
  if (status_) {
    ImGui::End();
  }

  // The dockspace over the rest; its centre lets the 3D view through.
  const ImGuiID dockspace = ImGui::GetID("MeridianDockspace");
  if (!layoutBuilt_) {
    buildLayout(dockspace);
  }
  ImGui::DockSpaceOverViewport(dockspace, viewport, ImGuiDockNodeFlags_PassthruCentralNode);
  if (const ImGuiDockNode *centre = ImGui::DockBuilderGetCentralNode(dockspace)) {
    viewportMin_ = centre->Pos;
    viewportMax_ = ImVec2(centre->Pos.x + centre->Size.x, centre->Pos.y + centre->Size.y);
  }
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  viewportHovered_ = !ImGui::GetIO().WantCaptureMouse && mouse.x >= viewportMin_.x &&
                     mouse.y >= viewportMin_.y && mouse.x < viewportMax_.x &&
                     mouse.y < viewportMax_.y;

  for (Panel &panel : panels_) {
    if (panel.ownsWindow) {
      if (panel.isOpen && panel.isOpen() && panel.draw) {
        panel.draw();
      }
      continue;
    }
    if (!panel.open) {
      continue;
    }
    if (ImGui::Begin(panel.title.c_str(), &panel.open)) {
      panel.draw();
    }
    ImGui::End();
  }

  if (showControls_) {
    ImGui::SetNextWindowSize(ImVec2(520, 0), ImGuiCond_Appearing);
    if (ImGui::Begin("Controls", &showControls_, ImGuiWindowFlags_NoDocking)) {
      for (const std::string &line : controls_) {
        ImGui::BulletText("%s", line.c_str());
      }
    }
    ImGui::End();
  }
}

void applyEditorStyle() {
  ImGuiStyle &style = ImGui::GetStyle();
  // The overlay draws into the sRGB swapchain, which encodes on write, so
  // colours are given in sRGB and stored linear (as the renderer does for
  // the default style).
  struct Linear {
    ImVec4 operator()(ImVec4 c) const {
      for (float *channel : {&c.x, &c.y, &c.z}) {
        *channel = *channel <= 0.04045f ? *channel / 12.92f
                                        : std::pow((*channel + 0.055f) / 1.055f, 2.4f);
      }
      return c;
    }
  } lin;
  style.WindowRounding = 4.0f;
  style.FrameRounding = 3.0f;
  style.TabRounding = 3.0f;
  style.GrabRounding = 3.0f;
  style.PopupRounding = 4.0f;
  style.WindowBorderSize = 1.0f;
  style.FramePadding = ImVec2(8, 4);
  style.ItemSpacing = ImVec2(8, 5);
  ImVec4 *c = style.Colors;
  const ImVec4 bg{0.11f, 0.115f, 0.125f, 0.97f};
  const ImVec4 panel{0.145f, 0.15f, 0.16f, 1.0f};
  const ImVec4 frame{0.19f, 0.2f, 0.215f, 1.0f};
  const ImVec4 accent{0.24f, 0.52f, 0.88f, 1.0f};
  c[ImGuiCol_WindowBg] = lin(bg);
  c[ImGuiCol_ChildBg] = lin(bg);
  c[ImGuiCol_PopupBg] = lin(ImVec4(0.1f, 0.105f, 0.115f, 0.98f));
  c[ImGuiCol_MenuBarBg] = lin(panel);
  c[ImGuiCol_TitleBg] = lin(panel);
  c[ImGuiCol_TitleBgActive] = lin(panel);
  c[ImGuiCol_TitleBgCollapsed] = lin(panel);
  c[ImGuiCol_FrameBg] = lin(frame);
  c[ImGuiCol_FrameBgHovered] = lin(ImVec4(0.25f, 0.26f, 0.28f, 1.0f));
  c[ImGuiCol_FrameBgActive] = lin(ImVec4(0.29f, 0.3f, 0.33f, 1.0f));
  c[ImGuiCol_Header] = lin(ImVec4(0.2f, 0.22f, 0.25f, 1.0f));
  c[ImGuiCol_HeaderHovered] = lin(ImVec4(0.26f, 0.29f, 0.34f, 1.0f));
  c[ImGuiCol_HeaderActive] = lin(ImVec4(0.3f, 0.34f, 0.4f, 1.0f));
  c[ImGuiCol_Button] = lin(frame);
  c[ImGuiCol_ButtonHovered] = lin(ImVec4(0.27f, 0.29f, 0.32f, 1.0f));
  c[ImGuiCol_ButtonActive] = lin(accent);
  c[ImGuiCol_CheckMark] = lin(accent);
  c[ImGuiCol_SliderGrab] = lin(accent);
  c[ImGuiCol_SliderGrabActive] = lin(ImVec4(0.35f, 0.62f, 0.95f, 1.0f));
  c[ImGuiCol_Tab] = lin(panel);
  c[ImGuiCol_TabHovered] = lin(ImVec4(0.26f, 0.29f, 0.34f, 1.0f));
  c[ImGuiCol_TabSelected] = lin(ImVec4(0.2f, 0.22f, 0.25f, 1.0f));
  c[ImGuiCol_TabSelectedOverline] = lin(accent);
  c[ImGuiCol_TabDimmed] = lin(panel);
  c[ImGuiCol_TabDimmedSelected] = lin(ImVec4(0.18f, 0.19f, 0.21f, 1.0f));
  c[ImGuiCol_DockingPreview] = lin(ImVec4(accent.x, accent.y, accent.z, 0.6f));
  c[ImGuiCol_Separator] = lin(ImVec4(0.22f, 0.23f, 0.25f, 1.0f));
  c[ImGuiCol_Border] = lin(ImVec4(0.06f, 0.06f, 0.07f, 1.0f));
}

} // namespace meridian::editor
