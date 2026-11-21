#include "include/media_kit_video/texture_sw.h"

#include <atomic>
#include <string>
#include <thread>

// Keep the raster consumer's texture reference after unregistering the output.
struct TestRegistrar {
  GObject parent;
  FlTexture* texture;
  guint notifications;
};
using TestRegistrarClass = GObjectClass;

static void registrar_interface_init(FlTextureRegistrarInterface* iface) {
  iface->register_texture = [](FlTextureRegistrar* registrar, FlTexture* texture) -> gboolean {
    auto* self = reinterpret_cast<TestRegistrar*>(registrar);
    g_assert_null(self->texture);
    self->texture = FL_TEXTURE(g_object_ref(texture));
    return TRUE;
  };
  iface->unregister_texture = [](FlTextureRegistrar*, FlTexture*) -> gboolean { return TRUE; };
  iface->mark_texture_frame_available = [](FlTextureRegistrar* registrar, FlTexture* texture) -> gboolean {
    auto* self = reinterpret_cast<TestRegistrar*>(registrar);
    g_assert_true(self->texture == texture);
    ++self->notifications;
    return TRUE;
  };
}

G_DEFINE_TYPE_WITH_CODE(TestRegistrar, test_registrar, G_TYPE_OBJECT,
    G_IMPLEMENT_INTERFACE(fl_texture_registrar_get_type(), registrar_interface_init))
static void test_registrar_init(TestRegistrar*) {}
static void test_registrar_class_init(TestRegistrarClass*) {}

static void exercise_software_output(bool play_video) {
  auto* registrar = static_cast<TestRegistrar*>(g_object_new(test_registrar_get_type(), nullptr));
  mpv_handle* player = mpv_create();
  g_assert_nonnull(player);
  g_assert_cmpint(mpv_set_option_string(player, "vo", "libmpv"), ==, 0);
  g_assert_cmpint(mpv_set_option_string(player, "ao", "null"), ==, 0);
  g_assert_cmpint(mpv_initialize(player), ==, 0);

  VideoOutput* output = video_output_new(FL_TEXTURE_REGISTRAR(registrar), nullptr,
      reinterpret_cast<gint64>(player), VideoOutputConfiguration(32, 18, false));
  auto* texture = FL_PIXEL_BUFFER_TEXTURE(registrar->texture);
  GSource* source = g_main_context_find_source_by_user_data(nullptr, output);
  g_assert_nonnull(source);
  g_source_ref(source);
  // Installing mpv's update callback requests a frame immediately.
  g_assert_cmpint(g_source_get_ready_time(source), ==, 0);

  const guint8* pixels = nullptr;
  guint32 width = 0, height = 0;
  g_autoptr(GError) error = nullptr;
  g_assert_false(texture_sw_copy_pixels(texture, &pixels, &width, &height, &error));
  g_assert_error(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK);

  if (play_video) {
    // Check both ends of an actual software-rendered frame, including its stride.
    std::string video = "memory://YUV4MPEG2 W32 H18 F12:1 Ip A1:1 C420jpeg\nFRAME\n";
    video.append(32 * 18, static_cast<char>(81));
    video.append(16 * 9, static_cast<char>(90));
    video.append(16 * 9, static_cast<char>(240));
    g_assert_cmpint(mpv_set_property_string(player, "pause", "yes"), ==, 0);
    const char* command[] = {"loadfile", video.c_str(), nullptr};
    g_assert_cmpint(mpv_command(player, command), ==, 0);
    const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    bool red = false;
    while (!red && g_get_monotonic_time() < deadline) {
      g_main_context_iteration(nullptr, FALSE);
      if (texture_sw_copy_pixels(texture, &pixels, &width, &height, nullptr)) {
        g_assert_cmpuint(width, ==, 32);
        g_assert_cmpuint(height, ==, 18);
        const guint8* last = pixels + (width * height - 1) * 4;
        red = pixels[0] > 180 && pixels[1] < 60 && last[0] > 180 && last[2] < 60;
      }
      g_usleep(1000);
    }
    if (!red) {
      g_test_message("No red frame, notifications=%u, dimensions=%ux%u, first RGB=%u/%u/%u",
                     registrar->notifications, width, height, pixels ? pixels[0] : 0,
                     pixels ? pixels[1] : 0, pixels ? pixels[2] : 0);
    }
    g_assert_true(red);
    g_assert_cmpuint(registrar->notifications, >, 0);
    // Close with a render already eligible to run, even on a paused/slow CI host.
    g_source_set_ready_time(source, 0);
  }

  const guint published = registrar->notifications;
  std::atomic<bool> copied{false}, closing{false};
  std::thread raster;
  if (play_video) {
    raster = std::thread([&] {
      do {
        const guint8* frame = nullptr;
        guint32 w = 0, h = 0;
        g_assert_true(texture_sw_copy_pixels(texture, &frame, &w, &h, nullptr));
        g_assert_cmpuint(frame[(w * h - 1) * 4], >, 180);
        copied.store(true);
      } while (!closing.load());
    });
    while (!copied.load()) std::this_thread::yield();
  }
  g_object_unref(output);
  if (play_video) {
    closing.store(true);
    raster.join();
  }
  g_assert_true(g_source_is_destroyed(source));
  mpv_terminate_destroy(player);
  while (g_main_context_iteration(nullptr, FALSE)) {}
  g_assert_cmpuint(registrar->notifications, ==, published);
  g_clear_error(&error);
  g_assert_cmpint(texture_sw_copy_pixels(texture, &pixels, &width, &height, &error),
                  ==, play_video);
  if (play_video) {
    g_assert_no_error(error);
    g_assert_cmpuint(pixels[0], >, 180);
  } else {
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK);
  }
  g_source_unref(source);
  g_clear_object(&registrar->texture);
  g_object_unref(registrar);
}

int main() {
  exercise_software_output(true);
  for (int i = 0; i < 12; ++i) exercise_software_output(false);
  return 0;
}
