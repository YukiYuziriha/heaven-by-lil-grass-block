@echo off
if not exist .cache mkdir .cache
zig c++ -target wasm32-wasi -O3 -fno-exceptions -fno-rtti -c tools/tune/preview.cpp -o .cache/tune.o || exit /b 1
zig cc -target wasm32-wasi -O3 -mexec-model=reactor -Wl,--export=prepare -Wl,--export=process .cache/tune.o -o .cache/tune.wasm
