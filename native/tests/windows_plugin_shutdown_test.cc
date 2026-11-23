// Copyright (c) 2026 BiliSail contributors. MIT license; see LICENSE.
#include <atomic>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

#include "thread_pool.h"

struct Lifecycle {
  std::promise<void> creating, release_create, manager_retiring;
  std::promise<void> rendering, release_render;
  std::atomic<bool> window_alive{true};
  std::vector<int> manager_events, platform_replies;
  int renders = 0;
} lifecycle;

namespace flutter {
class PluginRegistrarWindows {};
}
struct VideoOutputConfiguration {};
class VideoOutput {
 public:
  VideoOutput(int64_t handle, VideoOutputConfiguration,
              flutter::PluginRegistrarWindows*, ThreadPool* render)
      : handle_(handle), thread_pool_ref_(render) {
    lifecycle.manager_events.push_back(handle_ * 10);
    if (handle_ == 1) {
      lifecycle.creating.set_value();
      lifecycle.release_create.get_future().wait();
    }
  }
  ~VideoOutput() {
    thread_pool_ref_->Post([] {}).get();
    lifecycle.manager_events.push_back(handle_ * 10 + 9);
  }
  void SetTextureUpdateCallback(std::function<void(int64_t, int64_t, int64_t)> cb) {
    cb(handle_, 1, 1);
  }
  void SetSize(std::optional<int64_t>, std::optional<int64_t>) {
    lifecycle.manager_events.push_back(11);
    NotifyRender();
  }
  void SetViewportSize(std::optional<int64_t>, std::optional<int64_t>, uint64_t) {
    lifecycle.manager_events.push_back(12);
  }
  void NotifyRender();
  void RenderQueued();
  void CheckAndResize() {}
  void Render() {
    ++lifecycle.renders;
    if (handle_ == 1) {
      lifecycle.rendering.set_value();
      lifecycle.release_render.get_future().wait();
    } else if (lifecycle.renders == 1) {
      throw std::runtime_error("controlled draw failure");
    }
  }
  int64_t handle_;
  ThreadPool* thread_pool_ref_;
  std::mutex render_tasks_mutex_;
  bool destroyed_ = false, rendering_ = false;
  bool render_again_ = false, render_task_queued_ = false;
};

#define VIDEO_OUTPUT_H_
#include "video_output_manager.cc"

struct Channel {
  void SetMethodCallHandler(std::nullptr_t) {
    assert(false && "The engine has already disconnected the messenger");
  }
};
struct ObservedOutputManager : VideoOutputManager {
  using VideoOutputManager::VideoOutputManager;
  ~ObservedOutputManager() { lifecycle.manager_retiring.set_value(); }
};
auto GetCurrentThreadId() { return std::this_thread::get_id(); }
void PostMessageW(int, int, int, int) { assert(lifecycle.window_alive); }
void DestroyWindow(int) {
  assert(lifecycle.platform_replies == std::vector<int>({1, 2, 3, 4, 5}));
  assert(lifecycle.manager_events == std::vector<int>({10, 11, 12, 19, 20, 29}));
  lifecycle.window_alive = false;
}
class MediaKitVideoPlugin {
 public:
  ~MediaKitVideoPlugin();
  void RunOnMainThread(std::function<void()> task);
  void DrainMainThreadTasks();
  void QueueReply(int id) {
    RunOnMainThread([this, id] {
      assert(lifecycle.window_alive && std::this_thread::get_id() == platform_thread_);
      lifecycle.platform_replies.push_back(id);
    });
  }
  const int task_window_ = 1, kMainThreadTaskMessage = 2;
  std::thread::id platform_thread_ = std::this_thread::get_id();
  std::queue<std::function<void()>> main_thread_tasks_;
  std::mutex main_thread_tasks_mutex_;
  std::unique_ptr<Channel> channel_ = std::make_unique<Channel>();
  std::unique_ptr<ObservedOutputManager> video_output_manager_ =
      std::make_unique<ObservedOutputManager>(nullptr);
};
#include "shutdown_methods.inc"

int main() {
  auto plugin = std::make_unique<MediaKitVideoPlugin>();
  auto* owner = plugin.get();
  auto& manager = *owner->video_output_manager_;
  manager.Create(1, {}, [owner](auto...) { owner->QueueReply(1); },
                 [owner](bool ok) { assert(ok); owner->QueueReply(2); });
  lifecycle.creating.get_future().wait();
  manager.SetSize(1, 640, 360);
  manager.SetViewportSize(1, 320, 180, 1);
  manager.Dispose(1, [owner] { owner->QueueReply(3); });
  manager.Create(2, {}, [owner](auto...) { owner->QueueReply(4); },
                 [owner](bool ok) { assert(ok); owner->QueueReply(5); });

  std::thread release_work([] {
    lifecycle.manager_retiring.get_future().wait();
    assert(lifecycle.window_alive);
    lifecycle.release_create.set_value();
    lifecycle.rendering.get_future().wait();
    assert(lifecycle.window_alive);
    lifecycle.release_render.set_value();
  });
  plugin.reset();
  release_work.join();
  assert(!lifecycle.window_alive);

  // An exception in a render pass must leave the next notification schedulable.
  lifecycle.renders = 0;
  ThreadPool render(1);
  VideoOutput output(3, {}, nullptr, &render);
  output.NotifyRender();
  render.Post([] {}).get();
  output.NotifyRender();
  render.Post([] {}).get();
  assert(lifecycle.renders == 2);
}
