Import("env")
import os, shutil, subprocess, sys


def publish(source, target, env):
    build = env.subst("$BUILD_DIR")
    project = env.subst("$PROJECT_DIR")
    # dist/ is tracked in a public repo. A build that has cortana_secrets.h in it contains the
    # WireGuard private key and bridge token, so it goes to dist-private/, which git ignores.
    private = os.path.exists(os.path.join(project, "src", "cortana", "cortana_secrets.h"))
    dist = os.path.join(project, "dist-private" if private else "dist")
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
    if private:
        print("Contains your Cortana keys, so it was saved to dist-private/. Don't share these files.")

env.AddPostAction("$BUILD_DIR/firmware.bin", publish)
