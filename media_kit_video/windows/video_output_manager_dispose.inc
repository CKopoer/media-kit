// BiliSail lifecycle replacement for PiliPlus media_kit_video fd8421d (MIT; see LICENSE).

void VideoOutputManager::Dispose(int64_t handle,
                                 std::function<void()> on_disposed) {
  management_tasks_.Post([this, handle, on_disposed = std::move(on_disposed)] {
    video_outputs_.erase(handle);
    // The VideoOutput destructor has drained rendering and freed the mpv
    // context. Only now may Dart proceed to Player's delayed core destruction.
    on_disposed();
  });
}
