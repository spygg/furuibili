#!/usr/bin/env python3
# FuruiBilibili - 发版版本号同步脚本
#
# 版本号的唯一人工真源：src/core/version.h 里的 FURUI_APP_VERSION 宏；
# 其余位置全部由此脚本派生，避免“只改一处”导致上线时的错版和漏改。
#   1. src/core/version.h            改宏（唯一人工编辑点，也可以只让本脚本顺手改）
#   2. src/CMakeLists.txt            不用改（configure 时 file(READ) 自动注入 project VERSION）
#   3. src/version.json              version 字段 + downloads 各平台 URL 由本脚本改写
#   4. src/publish/version.json      若存在则同步为 3 的副本并校验一致
#
# desc/history（更新说明）是人工内容，本脚本不覆盖；发版时先手工编辑 version.json 补充：
#   python src/tools/release.py 1.3.23
# 脚本会写 Version.h、同步两份清单并校验一致，然后打印接下来要跑的 git 提交/打 tag 命令。
import json
import re
import shutil
import sys
from pathlib import Path

# GBK 控制台下 print 中文会直接 UnicodeEncodeError，降级为替换即可
if hasattr(sys.stdout, "reconfigure"):
    try:
        sys.stdout.reconfigure(errors="replace")
    except Exception:
        pass

ROOT = Path(__file__).resolve().parents[1]  # src/
VERSION_H = ROOT / "core" / "version.h"
MANIFEST = ROOT / "version.json"
MANIFEST_COPY = ROOT / "publish" / "version.json"

DOWNLOAD_TEMPLATES = {
    "windows": "https://github.com/spygg/furuibili/releases/download/v{v}/FuruiBilibili-windows-x64.zip",
    "linux": "https://github.com/spygg/furuibili/releases/download/v{v}/FuruiBilibili-linux-x86_64.AppImage",
    "macos": "https://github.com/spygg/furuibili/releases/download/v{v}/FuruiBilibili-macos-x86_64.zip",
    "android": "https://github.com/spygg/furuibili/releases/download/v{v}/FuruiBilibili-android-arm64-v8a.apk",
}


def fail(msg):
    print("ERROR: %s" % msg)
    sys.exit(1)


def read_version_from_header():
    text = VERSION_H.read_text(encoding="utf-8")
    m = re.search(r'#define\s+FURUI_APP_VERSION\s+"(\d+\.\d+\.\d+)"', text)
    if not m:
        fail("version.h 里找不到 FURUI_APP_VERSION 宏")
    return m.group(1), text


def bump_header(new_version):
    _, text = read_version_from_header()
    updated = re.sub(
        r'(#define\s+FURUI_APP_VERSION\s+)"\d+\.\d+\.\d+"',
        r'\1"%s"' % new_version,
        text,
    )
    if updated != text:
        VERSION_H.write_text(updated, encoding="utf-8", newline="\n")
        print("version.h: 版本号已改为 %s" % new_version)
    else:
        print("version.h: 已是 %s，无需改动" % new_version)


def sync_manifest(new_version):
    if not MANIFEST.exists():
        fail("找不到 %s" % MANIFEST)
    data = json.loads(MANIFEST.read_text(encoding="utf-8"))
    data["version"] = new_version
    data["downloads"] = {k: tpl.format(v=new_version) for k, tpl in DOWNLOAD_TEMPLATES.items()}
    text = json.dumps(data, ensure_ascii=False, indent=2) + "\n"
    MANIFEST.write_text(text, encoding="utf-8", newline="\n")
    if MANIFEST_COPY.exists():
        shutil.copyfile(MANIFEST, MANIFEST_COPY)
        if MANIFEST_COPY.read_text(encoding="utf-8") != text:
            fail("src/publish/version.json 与 src/version.json 不一致")
        print("src/publish/version.json: 已同步（与 src/version.json 一致）")
    else:
        print("src/publish/version.json: 不存在，跳过发布副本")
    print("version.json: version=%s，downloads %d 条 URL 已指向 v%s" % (new_version, len(data["downloads"]), new_version))


def main():
    if len(sys.argv) != 2:
        print("用法: python src/tools/release.py <版本号>   例如: python src/tools/release.py 1.3.23")
        sys.exit(2)
    new_version = sys.argv[1].strip()
    if not re.fullmatch(r"\d+\.\d+\.\d+", new_version):
        fail("版本号格式应为 x.y.z，收到: %r" % new_version)

    old_version, _ = read_version_from_header()
    bump_header(new_version)
    sync_manifest(new_version)

    print()
    print("接下来手工步骤（desc/history 更新说明请在 version.json 里手工编辑）:")
    print('  git add src/core/version.h src/version.json' + (' src/publish/version.json' if MANIFEST_COPY.exists() else ''))
    print('  git commit -m "release: v%s"' % new_version)
    print('  git tag -a v%s -m "v%s"' % (new_version, new_version))
    print("  git push origin main v%s   # tag 推送后触发 CI/Release" % new_version)


if __name__ == "__main__":
    main()
