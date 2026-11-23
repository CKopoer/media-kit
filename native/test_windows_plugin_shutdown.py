"""Run the real manager and plugin shutdown with controlled render completions."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

from test_windows_egl_surface import ROOT, method


class WindowsPluginShutdownTest(unittest.TestCase):
    def test_exit_drains_in_flight_management_rendering_and_platform_replies(self):
        compiler = shutil.which("g++") or shutil.which("clang++")
        if not compiler:
            self.skipTest("A C++17 compiler is needed for the plugin shutdown test")
        windows = ROOT / "media_kit_video/windows"
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory)
            (output / "flutter").mkdir()
            (output / "flutter/plugin_registrar_windows.h").touch()
            (output / "Windows.h").write_text(
                "#pragma once\n#define THREAD_PRIORITY_HIGHEST 2\n"
                "template<class T> void SetThreadPriority(T, int) {}\n")
            plugin = (windows / "media_kit_video_plugin.cc").read_text()
            tasks = (windows / "plugin_main_thread.inc").read_text()
            render = (windows / "video_output_dispose.inc").read_text()
            (output / "shutdown_methods.inc").write_text(
                method(plugin, "MediaKitVideoPlugin::~MediaKitVideoPlugin(")
                + method(tasks, "void MediaKitVideoPlugin::RunOnMainThread(")
                + method(tasks, "void MediaKitVideoPlugin::DrainMainThreadTasks(")
                + method(render, "void VideoOutput::NotifyRender(")
                + method(render, "void VideoOutput::RenderQueued("))
            binary = output / "windows-plugin-shutdown.exe"
            subprocess.run([
                compiler, "-std=c++17", "-pthread", "-Wall", "-Wextra", "-Werror",
                "-I", str(output), "-I", str(windows),
                str(ROOT / "native/tests/windows_plugin_shutdown_test.cc"),
                "-o", str(binary),
            ], check=True, timeout=60)
            subprocess.run([str(binary)], check=True, timeout=15)


if __name__ == "__main__":
    unittest.main()
