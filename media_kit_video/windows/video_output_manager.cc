// This file is a part of media_kit
// (https://github.com/media-kit/media-kit).
//
// Copyright © 2021 & onwards, Hitesh Kumar Saini <saini123hitesh@gmail.com>.
// All rights reserved.
// Use of this source code is governed by MIT license that can be found in the
// LICENSE file.

#include "video_output_manager.h"

VideoOutputManager::VideoOutputManager(
    flutter::PluginRegistrarWindows* registrar)
    : registrar_(registrar) {}

void VideoOutputManager::Create(
    int64_t handle,
    VideoOutputConfiguration configuration,
    std::function<void(int64_t, int64_t, int64_t)> texture_update_callback,
    std::function<void(bool)> on_created) {
  management_tasks_.Post([=] {
    bool created = false;
    try {
      if (video_outputs_.find(handle) == video_outputs_.end()) {
        auto instance = std::make_unique<VideoOutput>(
            handle, configuration, registrar_, thread_pool_.get());
        instance->SetTextureUpdateCallback(texture_update_callback);
        video_outputs_.insert(std::make_pair(handle, std::move(instance)));
      }
      created = true;
    } catch (...) {
      // An initialization failure must reject Create instead of
      // leaving Dart waiting for a texture forever.
    }
    on_created(created);
  });
}

void VideoOutputManager::SetSize(int64_t handle,
                                 std::optional<int64_t> width,
                                 std::optional<int64_t> height) {
  management_tasks_.Post([=] {
    if (video_outputs_.find(handle) != video_outputs_.end()) {
      video_outputs_[handle]->SetSize(width, height);
    }
  });
}

void VideoOutputManager::SetViewportSize(
    int64_t handle, std::optional<int64_t> width,
    std::optional<int64_t> height, uint64_t revision) {
  management_tasks_.Post([=] {
    const auto output = video_outputs_.find(handle);
    if (output != video_outputs_.end()) {
      output->second->SetViewportSize(width, height, revision);
    }
  });
}

#include "video_output_manager_dispose.inc"

VideoOutputManager::~VideoOutputManager() {
  // All accepted calls and their completion callbacks precede this barrier.
  management_tasks_.Post([this] { video_outputs_.clear(); }).get();
}
