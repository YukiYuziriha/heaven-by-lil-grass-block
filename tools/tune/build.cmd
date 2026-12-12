@echo off
setlocal
if not exist .cache mkdir .cache
pushd .cache || exit /b 1
set "src=..\tools\tune"
set "flags=/nologo /std:c++17 /O2 /fp:fast /EHsc"
cl %flags% /LD %src%\bridge.cpp /Fe:tune.dll || exit /b 1
cl %flags% %src%\tests.cpp /Fe:tune-tests.exe || exit /b 1
tune-tests.exe || exit /b 1
if /i "%~1"=="compare" (
    lib /nologo /machine:x64 /def:libfftw3f-3.def /out:fft.lib || exit /b 1
    cl %flags% /I. /I%src%\compat /D_USE_MATH_DEFINES /D_CRT_SECURE_NO_WARNINGS /LD %src%\refs.cpp %src%\bridge.cpp fat/src/retuner.cc fat/src/resampler.cc fat/src/resampler-table.cc %src%\at.c autotalent-0.2/mayer_fft.c fft.lib /Fe:refs.dll || exit /b 1
)
popd
