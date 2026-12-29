#!/bin/sh
# Run tools/ghidra/export.py with the PyGhidra and JPype wheels that ship with Ghidra.
# JPype 1.5.2 has wheels up to CPython 3.13, so uv provides that interpreter.
# Usage: run_export.sh <project dir> <project name> <program path> [--targets TSV] --out-dir DIR
set -eu
GHIDRA_INSTALL_DIR=${GHIDRA_INSTALL_DIR:-/opt/homebrew/opt/ghidra/libexec}
DIST="$GHIDRA_INSTALL_DIR/Ghidra/Features/PyGhidra/pypkg/dist"
export GHIDRA_INSTALL_DIR
exec uv run -q --no-project --python 3.13 \
    --with "$DIST/pyghidra-3.2.0-py3-none-any.whl" \
    --with "$DIST/jpype1-1.5.2-cp313-cp313-macosx_10_13_universal2.whl" \
    --with "$DIST/packaging-25.0-py3-none-any.whl" \
    --with "capstone>=5,<6" \
    python "$(dirname "$0")/export.py" "$@"
