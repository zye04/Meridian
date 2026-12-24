#pragma once

#include <meridian/control/settings.h>
#include <meridian/renderer/renderer.h>

namespace meridian::control {

// Registers every RendererSettings field the migration has reached (step 0
// of docs/designs/settings-and-commands.md: one of
// each type and phase).
void registerRendererSettings(Registry &registry);

} // namespace meridian::control
