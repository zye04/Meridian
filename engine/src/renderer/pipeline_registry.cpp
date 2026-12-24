#include "pipeline_registry.h"

#include <meridian/core/files.h>

#include <algorithm>
#include <fstream>
#include <future>
#include <iterator>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>
#include <utility>

namespace meridian {

namespace {

struct Recipe {
  VkDevice device = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  // Graphics: desc with its names and formats pointing into this struct
  // (see build). Compute: only `compute`.
  std::string vertex, mesh, fragment, compute;
  PipelineDesc desc;
  std::vector<VkFormat> formats;
  uint64_t hash = 0; // of the compiled shaders in `current`

  VkPipeline current = VK_NULL_HANDLE; // bound for the handle
  VkPipeline next = VK_NULL_HANDLE;    // built, not swapped in yet
  uint64_t nextHash = 0;

  std::vector<std::string> shaders() const {
    std::vector<std::string> names;
    for (const std::string *name : {&vertex, &mesh, &fragment, &compute}) {
      if (!name->empty()) {
        names.push_back(*name);
      }
    }
    return names;
  }
};

// The render thread alone changes the map; `mutex` keeps it from doing so
// while buildChangedPipelines, on another thread, reads the recipes.
struct Registry {
  std::mutex mutex;
  std::unordered_map<VkPipeline, Recipe> pipelines;
  // Every shader loaded so far, with the hash last seen.
  std::unordered_map<std::string, uint64_t> shaders;
  bool swapped = false; // any `current` differs from its handle
};

Registry &registry() {
  static Registry instance;
  return instance;
}

// FNV-1a of the compiled file; 0 if there is none.
uint64_t fileHash(const std::string &shader) {
  std::ifstream file(shaderDirectory() / (shader + ".spv"), std::ios::binary);
  const std::string bytes(std::istreambuf_iterator<char>(file), {});
  uint64_t hash = bytes.empty() ? 0 : 14695981039346656037ull;
  for (const char byte : bytes) {
    hash = (hash ^ uint8_t(byte)) * 1099511628211ull;
  }
  return hash;
}

uint64_t combinedHash(const Recipe &recipe,
                      const std::unordered_map<std::string, uint64_t> &hashes) {
  uint64_t hash = 0;
  for (const std::string &shader : recipe.shaders()) {
    hash = hash * 1099511628211ull + hashes.at(shader);
  }
  return hash;
}

VkPipeline build(const Recipe &recipe) {
  if (!recipe.compute.empty()) {
    return buildComputePipeline(recipe.device, recipe.compute.c_str(), recipe.layout);
  }
  PipelineDesc desc = recipe.desc;
  desc.vertexShader = recipe.vertex.empty() ? nullptr : recipe.vertex.c_str();
  desc.meshShader = recipe.mesh.empty() ? nullptr : recipe.mesh.c_str();
  desc.fragmentShader = recipe.fragment.empty() ? nullptr : recipe.fragment.c_str();
  desc.colorFormats = recipe.formats;
  return buildGraphicsPipeline(recipe.device, desc);
}

VkPipeline add(Recipe recipe) {
  Registry &r = registry();
  const std::lock_guard lock(r.mutex);
  for (const std::string &shader : recipe.shaders()) {
    r.shaders[shader] = fileHash(shader);
  }
  recipe.hash = combinedHash(recipe, r.shaders);
  const VkPipeline handle = build(recipe);
  recipe.current = handle;
  r.pipelines.insert_or_assign(handle, std::move(recipe));
  return handle;
}

void dropNext(Recipe &recipe) {
  if (recipe.next) {
    vkDestroyPipeline(recipe.device, recipe.next, nullptr);
    recipe.next = VK_NULL_HANDLE;
  }
}

} // namespace

VkPipeline createGraphicsPipeline(VkDevice device, const PipelineDesc &desc) {
  const auto text = [](const char *name) { return std::string(name ? name : ""); };
  Recipe recipe;
  recipe.device = device;
  recipe.layout = desc.layout;
  recipe.vertex = text(desc.vertexShader);
  recipe.mesh = text(desc.meshShader);
  recipe.fragment = text(desc.fragmentShader);
  recipe.desc = desc;
  recipe.formats.assign(desc.colorFormats.begin(), desc.colorFormats.end());
  return add(std::move(recipe));
}

VkPipeline createComputePipeline(VkDevice device, const char *shader, VkPipelineLayout layout) {
  Recipe recipe;
  recipe.device = device;
  recipe.layout = layout;
  recipe.compute = shader;
  return add(std::move(recipe));
}

void bindPipeline(VkCommandBuffer cmd, VkPipelineBindPoint bindPoint, VkPipeline pipeline) {
  const Registry &r = registry();
  if (r.swapped) {
    if (const auto it = r.pipelines.find(pipeline); it != r.pipelines.end()) {
      pipeline = it->second.current;
    }
  }
  vkCmdBindPipeline(cmd, bindPoint, pipeline);
}

void destroyPipeline(VkDevice device, VkPipeline pipeline) {
  if (!pipeline) {
    return;
  }
  Registry &r = registry();
  const std::lock_guard lock(r.mutex);
  if (const auto it = r.pipelines.find(pipeline); it != r.pipelines.end()) {
    dropNext(it->second);
    if (it->second.current != pipeline) {
      vkDestroyPipeline(device, it->second.current, nullptr);
    }
    r.pipelines.erase(it);
  }
  // Kept until now even if swapped out, so that no new pipeline could get
  // the same handle.
  vkDestroyPipeline(device, pipeline, nullptr);
}

ShaderReload buildChangedPipelines() {
  Registry &r = registry();
  const std::lock_guard lock(r.mutex);
  std::unordered_map<std::string, uint64_t> hashes;
  std::set<std::string> changed;
  for (const auto &[shader, seen] : r.shaders) {
    hashes[shader] = fileHash(shader);
    if (hashes[shader] != seen) {
      changed.insert(shader);
    }
  }

  ShaderReload result;
  std::vector<Recipe *> work;
  for (auto &[handle, recipe] : r.pipelines) {
    dropNext(recipe);
    for (const std::string &shader : recipe.shaders()) {
      changed.erase(shader);
    }
    recipe.nextHash = combinedHash(recipe, hashes);
    if (recipe.nextHash != recipe.hash) {
      work.push_back(&recipe);
    }
  }
  // A compute shader without a pipeline ran once and was destroyed. A graphics
  // one is a variant the current settings don't use: made fresh when they do.
  std::copy_if(changed.begin(), changed.end(), std::back_inserter(result.loadOnly),
               [](const std::string &shader) { return shader.ends_with(".comp"); });

  // The scene's pipelines take seconds one after another: half the cores.
  const size_t batch = std::max(1u, std::thread::hardware_concurrency() / 2);
  for (size_t first = 0; first < work.size(); first += batch) {
    std::vector<std::future<VkPipeline>> builds;
    const size_t last = std::min(first + batch, work.size());
    for (size_t i = first; i < last; ++i) {
      builds.push_back(std::async(std::launch::async, [&, i] { return build(*work[i]); }));
    }
    for (size_t i = first; i < last; ++i) {
      try {
        work[i]->next = builds[i - first].get();
      } catch (const std::exception &error) {
        result.error = work[i]->shaders().back() + ": " + error.what();
      }
    }
  }
  if (!result.error.empty()) {
    for (Recipe *recipe : work) {
      dropNext(*recipe);
    }
    return result;
  }
  r.shaders = std::move(hashes);
  result.pipelines = uint32_t(work.size());
  return result;
}

void swapChangedPipelines() {
  Registry &r = registry();
  const std::lock_guard lock(r.mutex);
  for (auto &[handle, recipe] : r.pipelines) {
    if (!recipe.next) {
      continue;
    }
    if (recipe.current != handle) {
      vkDestroyPipeline(recipe.device, recipe.current, nullptr);
    }
    recipe.current = std::exchange(recipe.next, VK_NULL_HANDLE);
    recipe.hash = recipe.nextHash;
    r.swapped = true;
  }
}

} // namespace meridian
