Import("env")
import os, shutil, subprocess, sys


def publish(source, target, env):
    build = env.subst("$BUILD_DIR")
    dist = os.path.join(env.subst("$PROJECT_DIR"), "dist")
    os.makedirs(dist, exist_ok=True)

    app = os.path.join(build, "firmware.bin")
    plain = os.path.join(dist, "TDeckPersonalDashboard-app.bin")
    shutil.copy2(app, plain)

    boot = os.path.join(build, "bootloader.bin")
    parts = os.path.join(build, "partitions.bin")
    merged = os.path.join(dist, "TDeckPersonalDashboard-full-flash.bin")

    esptool_py = os.path.join(env.PioPlatform().get_package_dir("tool-esptoolpy"), "esptool.py")
    if os.path.exists(merged):
        os.remove(merged)
    cmd = [sys.executable, esptool_py, "--chip", "esp32s3", "merge_bin", "-o", merged,
           "--flash_mode", env.subst("${__get_board_flash_mode(__env__)}"),
           "--flash_freq", env.subst("${__get_board_f_image(__env__)}"), "--flash_size", "16MB",
           "0x0", boot, "0x8000", parts, "0x10000", app]
    subprocess.check_call(cmd)

env.AddPostAction("$BUILD_DIR/firmware.bin", publish)
