"""下载固定版本的源码依赖，保留已有的本地修改。"""
from pathlib import Path
import argparse
import subprocess

ROOT = Path(__file__).resolve().parent.parent / "deps"
REPOS = {
    "ESP32Async/AsyncTCP": "ebe4ea5cdf418e9e66fff98b654f0b825b45bca1",
    "schreibfaul1/ESP32-audioI2S": "6d10622202f8c70977c098943f72aa2e738563b5",
    "ESP32Async/ESPAsyncWebServer": "fa6dcf4fe88d1c0ffcdc2ff8fa74680b22c7d45a",
    "espressif/arduino-esp32": "bc8ab15634eb0402d39e1e259a5a4a29be3e6e1c",
    "espressif/esp32-camera": "823cf9d4056e47a926a095d9f7a3a250a9ee99cd",
    "thelastoutpostworkshop/gpio_viewer": "4f5a1ba611879c07539d74454e674b08e6163046",
}


def prepare(repo, revision):
    directory = ROOT / repo.split("/")[1]
    if not directory.exists():
        subprocess.run(["git", "init", "-q", directory], check=True)
        subprocess.run(["git", "remote", "add", "origin", f"https://github.com/{repo}.git"],
                       cwd=directory, check=True)
    if not (directory / ".git").exists():
        raise SystemExit(f"非 Git 目录，请检查 {directory}")
    head = subprocess.run(["git", "rev-parse", "--verify", "-q", "HEAD"],
                          cwd=directory, capture_output=True, text=True).stdout.strip()
    if not head:
        subprocess.run(["git", "fetch", "--depth=1", "origin", revision], cwd=directory, check=True)
        subprocess.run(["git", "checkout", "--detach", revision], cwd=directory, check=True)
    elif head != revision:
        raise SystemExit(f"{repo} 版本不一致，请先备份并移走 {directory}")
    print(repo, revision[:10])


APPS = {
    "web_camera": {"esp32-camera"},
    "web_radio": {"ESP32-audioI2S"},
    "gpio_viewer": {"AsyncTCP", "ESPAsyncWebServer", "gpio_viewer"},
}

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("example", nargs="?", choices=APPS)
    args = parser.parse_args()
    for name, commit in REPOS.items():
        if args.example and name.split("/")[-1] not in APPS[args.example] | {"arduino-esp32"}:
            continue
        prepare(name, commit)
