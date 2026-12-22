#include "game_panels.h"

#include <imgui.h>

namespace {

void runWeather(meridian::editor::EditorShell &shell, std::string_view name) {
  shell.run("weather " + std::string(name));
}

void drawWorldPanel(meridian::editor::EditorShell &shell, meridian::app::App &app,
                    MeridianGame &game) {
  ImGui::Text("Game time %.1f s", app.clock.seconds);
  ImGui::Checkbox("freeze time", &app.clock.frozen);
  ImGui::SeparatorText("Weather (blends over 20 game s)");
  for (const std::string_view name : meridian::kWeatherPresets) {
    if (ImGui::Button(name.data())) {
      runWeather(shell, name);
    }
    ImGui::SameLine();
  }
  ImGui::NewLine();
  ImGui::SeparatorText("Sun");
  const Look &look = game.gradePanel().look();
  ImGui::Text("Azimuth %.1f deg, elevation %.1f deg (Grade panel)", look.sunAzimuthDegrees,
              look.sunElevationDegrees);
  if (ImGui::Button("Open the Grade panel")) {
    game.gradePanel().setVisible(true);
  }
}

} // namespace

void addGamePanels(meridian::editor::EditorShell &shell, meridian::app::App &app,
                   MeridianGame &game) {
  using meridian::editor::Dock;
  shell.setWorldMenu([&shell] {
    if (ImGui::BeginMenu("Weather")) {
      for (const std::string_view name : meridian::kWeatherPresets) {
        if (ImGui::MenuItem(name.data())) {
          runWeather(shell, name);
        }
      }
      ImGui::EndMenu();
    }
  });
  // Draws its own window (Game::drawPanels): the editor docks and toggles it.
  shell.addPanel({.title = "Grade",
                  .dock = Dock::Left,
                  .ownsWindow = true,
                  .isOpen = [&game] { return game.gradePanel().visible(); },
                  .setOpen = [&game](bool open) { game.gradePanel().setVisible(open); }});
  shell.addPanel({.title = "World", .dock = Dock::Right, .draw = [&shell, &app, &game] {
                    drawWorldPanel(shell, app, game);
                  }});
}
