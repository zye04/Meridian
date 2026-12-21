#include <meridian/control/inspector.h>

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>

namespace meridian::control {

namespace {

bool matches(std::string_view key, std::string_view doc, const char *filter) {
  if (!filter[0]) {
    return true;
  }
  const auto contains = [&](std::string_view text) {
    const size_t n = std::strlen(filter);
    if (n > text.size()) {
      return false;
    }
    for (size_t i = 0; i + n <= text.size(); ++i) {
      bool same = true;
      for (size_t j = 0; j < n && same; ++j) {
        same = std::tolower(static_cast<unsigned char>(text[i + j])) ==
               std::tolower(static_cast<unsigned char>(filter[j]));
      }
      if (same) {
        return true;
      }
    }
    return false;
  };
  return contains(key) || contains(doc);
}

// One widget for a value; true when it changed this frame.
bool widget(const Setting &s, const char *label, Value &value) {
  switch (s.type) {
  case Type::Bool: {
    bool v = std::get<bool>(value);
    if (ImGui::Checkbox(label, &v)) {
      value = v;
      return true;
    }
    return false;
  }
  case Type::Int: {
    int v = std::get<int>(value);
    const bool changed =
        s.spec.range ? ImGui::SliderInt(label, &v, static_cast<int>(s.spec.range->min),
                                        static_cast<int>(s.spec.range->max), "%d",
                                        ImGuiSliderFlags_AlwaysClamp)
                     : ImGui::DragInt(label, &v);
    if (changed) {
      value = v;
    }
    return changed;
  }
  case Type::Float: {
    float v = std::get<float>(value);
    const bool changed = s.spec.range
                             ? ImGui::SliderFloat(label, &v, s.spec.range->min, s.spec.range->max,
                                                  "%.3f", ImGuiSliderFlags_AlwaysClamp)
                             : ImGui::DragFloat(label, &v, 0.01f);
    if (changed) {
      value = v;
    }
    return changed;
  }
  case Type::Enum: {
    const int current = std::get<int>(value);
    const char *preview = "?";
    for (const EnumName &n : s.spec.names) {
      if (n.value == current) {
        preview = n.name.data();
      }
    }
    bool changed = false;
    if (ImGui::BeginCombo(label, preview)) {
      for (const EnumName &n : s.spec.names) {
        const bool selected = n.value == current;
        if (ImGui::Selectable(n.name.data(), selected) && !selected) {
          value = n.value;
          changed = true;
        }
      }
      ImGui::EndCombo();
    }
    return changed;
  }
  case Type::String: {
    char buffer[256];
    std::snprintf(buffer, sizeof(buffer), "%s", std::get<std::string>(value).c_str());
    if (ImGui::InputText(label, buffer, sizeof(buffer), ImGuiInputTextFlags_EnterReturnsTrue)) {
      value = std::string(buffer);
      return true;
    }
    return false;
  }
  case Type::Vec3: {
    Vec3 v = std::get<Vec3>(value);
    float xyz[3] = {v.x, v.y, v.z};
    if (ImGui::DragFloat3(label, xyz, 0.01f)) {
      value = Vec3{xyz[0], xyz[1], xyz[2]};
      return true;
    }
    return false;
  }
  }
  return false;
}

ImVec4 sourceColour(Layer layer) {
  switch (layer) {
  case Layer::Default:
    return {0.55f, 0.55f, 0.55f, 1.0f};
  case Layer::Live:
    return {1.0f, 0.78f, 0.3f, 1.0f};
  default:
    return {0.45f, 0.75f, 1.0f, 1.0f};
  }
}

} // namespace

InspectorResult Inspector::draw(Stack &stack, bool *open) {
  ImGui::SetNextWindowSize(ImVec2(520, 560), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowPos(ImVec2(40, 40), ImGuiCond_FirstUseEver);
  InspectorResult result;
  if (ImGui::Begin("Settings (F2)###settings", open)) {
    result = drawContents(stack);
  }
  ImGui::End();
  return result;
}

InspectorResult Inspector::drawContents(Stack &stack) {
  InspectorResult result;
  Registry &registry = stack.registry();
  ImGui::TextDisabled("Edits apply on the next frame and print as set commands.");
  ImGui::SetNextItemWidth(-1.0f);
  ImGui::InputTextWithHint("##filter", "search key or description", filter_, sizeof(filter_));
  ImGui::Separator();

  const std::vector<const Setting *> settings = registry.sorted();
  std::string_view domain;
  bool domainOpen = false;
  for (const Setting *s : settings) {
    const std::string_view key = s->spec.key;
    if (!matches(key, s->spec.doc, filter_)) {
      continue;
    }
    const std::string_view thisDomain = key.substr(0, key.find('.'));
    if (thisDomain != domain) {
      domain = thisDomain;
      domainOpen = ImGui::CollapsingHeader(std::string(domain).c_str(),
                                           ImGuiTreeNodeFlags_DefaultOpen);
    }
    if (!domainOpen) {
      continue;
    }
    ImGui::PushID(key.data(), key.data() + key.size());
    const std::string name(key.substr(key.find('.') + 1));
    const bool load = s->spec.phase == Phase::Load;
    const auto staged = stack.staged().find(std::string(key));
    Value value = load && staged != stack.staged().end() ? staged->second : registry.get(*s);

    ImGui::SetNextItemWidth(220.0f);
    const bool changed = widget(*s, name.c_str(), value);
    // Sliders and drags apply every frame of the drag (live) but commit,
    // and print, once on release.
    const bool committed = (changed && (s->type == Type::Bool || s->type == Type::Enum ||
                                        s->type == Type::String)) ||
                           ImGui::IsItemDeactivatedAfterEdit();
    if (ImGui::IsItemHovered()) {
      ImGui::BeginTooltip();
      ImGui::TextUnformatted(std::string(key).c_str());
      ImGui::PushTextWrapPos(420.0f);
      ImGui::TextUnformatted(std::string(s->spec.doc).c_str());
      ImGui::PopTextWrapPos();
      ImGui::TextDisabled("%s, default %s", phaseName(s->spec.phase),
                          registry.format(*s, s->defaultValue).c_str());
      if (s->spec.phase != Phase::Live) {
        ImGui::TextDisabled("%s", std::string(s->spec.why).c_str());
      }
      ImGui::EndTooltip();
    }
    bool valid = true;
    if (changed) {
      try {
        if (load) {
          if (value == registry.get(*s)) {
            stack.unstage(key);
          } else {
            stack.stage(key, value);
          }
        } else {
          stack.put(Layer::Live, key, value, "inspector");
          stack.resolve();
          result.changed = true;
        }
      } catch (const std::invalid_argument &) {
        valid = false; // e.g. a drag to a non-finite value: the old value stays
      }
    }
    if (committed && valid) {
      result.commands.push_back("set " + std::string(key) + "=" + registry.format(*s, value));
    }

    // Where the value comes from, the phase badge, and a reset of the live edit.
    ImGui::SameLine();
    const Layer source = stack.source(key);
    ImGui::TextColored(sourceColour(source), "%s", layerName(source));
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("%s", stack.origin(key).c_str());
    }
    if (s->spec.phase == Phase::Rebuild) {
      ImGui::SameLine();
      ImGui::TextColored({0.9f, 0.6f, 0.3f, 1.0f}, "[stall]");
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Changing it waits for the GPU: %s", std::string(s->spec.why).c_str());
      }
    }
    if (load && stack.staged().contains(std::string(key))) {
      ImGui::SameLine();
      ImGui::TextColored({1.0f, 0.4f, 0.35f, 1.0f}, "[restart]");
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Takes effect after a restart: %s", std::string(s->spec.why).c_str());
      }
    }
    if (source == Layer::Live) {
      ImGui::SameLine();
      if (ImGui::SmallButton("reset")) {
        stack.erase(Layer::Live, key);
        stack.resolve();
        result.changed = true;
        result.commands.push_back("reset " + std::string(key));
      }
    }
    ImGui::PopID();
  }

  if (!stack.staged().empty()) {
    ImGui::Separator();
    ImGui::TextColored({1.0f, 0.4f, 0.35f, 1.0f}, "%zu change(s) need a restart.",
                       stack.staged().size());
    if (ImGui::Button("Restart with these settings")) {
      result.restart = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Discard")) {
      const std::map<std::string, Value> staged = stack.staged(); // a copy: unstage edits it
      for (const auto &[key, value] : staged) {
        stack.unstage(key);
      }
    }
  }
  return result;
}

} // namespace meridian::control
