set -e

python prebuild.py

rm -rf web/lib
mkdir web/lib

SRC=$(find src/ -name "*.c")

emcc $SRC -Iinclude/ -s -Os \
    -sEXPORTED_RUNTIME_METHODS=ccall \
    -sALLOW_MEMORY_GROWTH=1 \
    -o web/lib/pocketpy.js
