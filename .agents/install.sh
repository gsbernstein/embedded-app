#!/usr/bin/env bash
set -euo pipefail

IDF_VERSION="v5.3.2"
IDF_DIR="$HOME/esp/esp-idf"

# 1. System packages for Simulator, Catch2 tests, and ESP-IDF
sudo DEBIAN_FRONTEND=noninteractive apt-get update
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    libsdl2-dev \
    libsdl2-image-dev \
    libssl-dev \
    flex \
    bison \
    gperf \
    python3-pip \
    python3-venv \
    cmake \
    ninja-build \
    ccache \
    libffi-dev \
    dfu-util \
    libusb-1.0-0 \
    gdb

# 2. Repository submodules
git submodule update --init --recursive

# 3. ESP-IDF checkout validated at exact required tag
mkdir -p "$(dirname "$IDF_DIR")"
if [ ! -e "$IDF_DIR" ]; then
    git clone --depth 1 -b "$IDF_VERSION" --recursive --shallow-submodules \
        https://github.com/espressif/esp-idf.git "$IDF_DIR"
elif [ ! -d "$IDF_DIR/.git" ]; then
    echo "Error: $IDF_DIR exists but is not a git repository; cannot verify ESP-IDF $IDF_VERSION." >&2
    exit 1
else
    current_version="$(git -C "$IDF_DIR" describe --tags --exact-match 2>/dev/null || true)"
    if [ "$current_version" != "$IDF_VERSION" ]; then
        if ! git -C "$IDF_DIR" diff --quiet || ! git -C "$IDF_DIR" diff --cached --quiet; then
            echo "Error: $IDF_DIR is at '${current_version:-unknown}' with uncommitted changes; expected $IDF_VERSION." >&2
            exit 1
        fi
        git -C "$IDF_DIR" fetch --depth 1 origin "refs/tags/$IDF_VERSION:refs/tags/$IDF_VERSION"
        git -C "$IDF_DIR" checkout --detach "$IDF_VERSION"
        verified_version="$(git -C "$IDF_DIR" describe --tags --exact-match 2>/dev/null || true)"
        if [ "$verified_version" != "$IDF_VERSION" ]; then
            echo "Error: Failed to verify ESP-IDF checkout at $IDF_VERSION (got '${verified_version:-unknown}')." >&2
            exit 1
        fi
    fi
    git -C "$IDF_DIR" submodule update --init --recursive
fi

# 4. ESP-IDF esp32s3 toolchain, esp-clang, and pyclang
"$IDF_DIR/install.sh" esp32s3
(
    # export.sh references unbound variables and non-zero probes; disable strict flags while sourcing
    set +euo pipefail
    . "$IDF_DIR/export.sh"
    set -euo pipefail

    case "$(command -v clang-tidy || true)" in
        *esp-clang*) ;;
        *) idf_tools.py install esp-clang ;;
    esac
    python -c "import pyclang" 2>/dev/null || pip install --no-input --upgrade pyclang
)

# 5. Python formatting tools required by .github/workflows/python.yml
export PATH="$HOME/.local/bin:$PATH"
for tool in black isort; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        if command -v pipx >/dev/null 2>&1; then
            pipx install "$tool"
        else
            python3 -m pip install --no-input --user "$tool" || \
                python3 -m pip install --no-input --user --break-system-packages "$tool"
        fi
    fi
done
command -v black >/dev/null 2>&1
command -v isort >/dev/null 2>&1

need_local_bin_path=0
case "$(command -v black):$(command -v isort)" in
    *"$HOME/.local/bin/"*) need_local_bin_path=1 ;;
esac

# 6. Persist environment in ~/.bashrc for non-interactive shells without touching unrelated case blocks
python3 - "$HOME/.bashrc" "$need_local_bin_path" <<'PY'
import pathlib
import re
import sys

bashrc = pathlib.Path(sys.argv[1])
need_local_bin = sys.argv[2] == "1"

text = bashrc.read_text(encoding="utf-8", errors="surrogateescape") if bashrc.exists() else ""

# Only remove the exact standard Debian/Ubuntu non-interactive early-return guard
guard_re = re.compile(
    r"(?m)^(?:# If not running interactively, don't do anything\n)?"
    r"case \$- in\n"
    r"[ \t]*\*i\*\)[ \t]*;;\n"
    r"[ \t]*\*\)[ \t]*return[ \t]*;;\n"
    r"esac\n?"
)
text = guard_re.sub("", text)

required_lines = ['export IDF_PATH="$HOME/esp/esp-idf"']
if need_local_bin:
    required_lines.append('export PATH="$HOME/.local/bin:$PATH"')

existing = set(text.splitlines())
missing = [line for line in required_lines if line not in existing]
if missing:
    if text and not text.endswith("\n"):
        text += "\n"
    text += "\n".join(missing) + "\n"

bashrc.write_text(text, encoding="utf-8", errors="surrogateescape")
PY
