#!/bin/sh
# Run tools/ghidra/staged_analysis.py with the PyGhidra and JPype wheels that ship with Ghidra
# (see run_export.sh).
# Usage: run_staged.sh <project dir> <project name> <program path> --seeds TSV [--skip-seed]
# Env: MAXMEM (Java heap, default 24G), HEAP_DUMP_DIR (default ~/w3-work/ghidra/heapdumps)
set -eu
GHIDRA_INSTALL_DIR=${GHIDRA_INSTALL_DIR:-/opt/homebrew/opt/ghidra/libexec}
DIST="$GHIDRA_INSTALL_DIR/Ghidra/Features/PyGhidra/pypkg/dist"
export GHIDRA_INSTALL_DIR
exec uv run -q --no-project --python 3.13 \
    --with "$DIST/pyghidra-3.2.0-py3-none-any.whl" \
    --with "$DIST/jpype1-1.5.2-cp313-cp313-macosx_10_13_universal2.whl" \
    --with "$DIST/packaging-25.0-py3-none-any.whl" \
    python "$(dirname "$0")/staged_analysis.py" "$@"
