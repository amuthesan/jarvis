#!/bin/bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -L)"
cd "$SCRIPT_DIR"

# Avoid iCloud Drive syncing gigabytes of CMake build artifacts on macOS
if [[ "$(uname -s)" == "Darwin" && "$PWD" == *"/Documents/"* && ! -e build ]]; then
    mkdir -p build.nosync
    ln -s build.nosync build
fi

# Resolve ESP-IDF environment if not already sourced
if [ -z "$IDF_PATH" ] || [ ! -f "$IDF_PATH/tools/idf.py" ]; then
    if [ -f "$HOME/esp/esp-idf/export.sh" ]; then
        # Standard ESP-IDF installation
        # shellcheck disable=SC1091
        source "$HOME/esp/esp-idf/export.sh"
    elif [ -d "$HOME/.platformio/packages/framework-espidf" ]; then
        # PlatformIO ESP-IDF toolchain fallback
        export IDF_PATH="$HOME/.platformio/packages/framework-espidf"
        export IDF_TOOLS_PATH="${IDF_TOOLS_PATH:-$HOME/.espressif}"
        export IDF_PYTHON_ENV_PATH="${IDF_PYTHON_ENV_PATH:-$HOME/.platformio/penv}"

        EXTRA_PATHS="$HOME/.platformio/packages/toolchain-xtensa-esp-elf/bin"
        NINJA_BIN_DIR=$(ls -d "$IDF_TOOLS_PATH"/tools/ninja/* 2>/dev/null | sort -V | tail -n 1)
        [ -n "$NINJA_BIN_DIR" ] && EXTRA_PATHS="$EXTRA_PATHS:$NINJA_BIN_DIR"

        CMAKE_BIN_DIR=$(ls -d "$IDF_TOOLS_PATH"/tools/cmake/*/CMake.app/Contents/bin "$IDF_TOOLS_PATH"/tools/cmake/*/bin 2>/dev/null | sort -V | tail -n 1)
        [ -n "$CMAKE_BIN_DIR" ] && EXTRA_PATHS="$EXTRA_PATHS:$CMAKE_BIN_DIR"

        [ -d "$IDF_PYTHON_ENV_PATH/bin" ] && EXTRA_PATHS="$EXTRA_PATHS:$IDF_PYTHON_ENV_PATH/bin"
        export PATH="$EXTRA_PATHS:$PATH"
    else
        echo "Error: ESP-IDF environment not found."
        echo "Please source your ESP-IDF export.sh (e.g. 'source ~/esp/esp-idf/export.sh') before running ./build.sh."
        exit 1
    fi
fi

PYTHON_BIN="python3"
if [ -n "$IDF_PYTHON_ENV_PATH" ] && [ -x "$IDF_PYTHON_ENV_PATH/bin/python" ]; then
    PYTHON_BIN="$IDF_PYTHON_ENV_PATH/bin/python"
elif command -v python >/dev/null 2>&1; then
    PYTHON_BIN="python"
fi

BOARD="${1:-hosyond-es3c28p}"
shift || true

echo "Building J.A.R.V.I.S. firmware for board: $BOARD"
echo "  IDF_PATH : $IDF_PATH"
echo "  Project  : $(pwd -L)"

"$PYTHON_BIN" scripts/build.py "$BOARD" --language en-US --wake-word wn9_jarvis_tts "$@"
