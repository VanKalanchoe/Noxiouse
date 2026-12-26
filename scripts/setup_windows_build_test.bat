@echo off
rem The engine with its tests (NoxToolsTest, NoxNetTest, NoxAudioTest).
call "%~dp0setup_windows_build.bat" -DNOX_BUILD_TESTS=ON %*
