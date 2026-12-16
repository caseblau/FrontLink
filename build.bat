@echo off
rem FrontLink: builds the engine module (build\basic_network.codelib) and the headless tests (build\frontlink_tests.exe),
rem then runs the tests. Needs the Visual Studio C++ tools, 2019 or later (found with vswhere).
rem   build.bat           build and test
rem   build.bat notest    build only
rem   build.bat asan      the tests with AddressSanitizer (build\asan\frontlink_tests.exe), then run them
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VS="
if exist "%VSWHERE%" for /f "usebackq delims=" %%i in (`call "%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS (echo No Visual Studio C++ tools found & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || (echo vcvars64 failed & exit /b 1)
cd /d "%~dp0"
if not exist build\obj mkdir build\obj
rem the version and repository of release.json, for the module's "a newer FrontLink is out" (GitHub Actions: this repository)
set "FLVER=0.0.0"
set "FLREPO="
if exist release.json for /f "usebackq delims=" %%v in (`powershell -NoProfile -Command "(Get-Content -Raw release.json | ConvertFrom-Json).version"`) do set "FLVER=%%v"
if exist release.json for /f "usebackq delims=" %%v in (`powershell -NoProfile -Command "(Get-Content -Raw release.json | ConvertFrom-Json).repo"`) do set "FLREPO=%%v"
if defined GITHUB_REPOSITORY set "FLREPO=%GITHUB_REPOSITORY%"
> build\obj\fl_version.h (
  echo // made by build.bat from release.json
  echo #define FL_VERSION "%FLVER%"
  echo #define FL_REPO "%FLREPO%"
)

set FLAGS=/nologo /std:c++17 /EHsc /W4 /wd4127 /wd4100 /O2 /MD /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /Isrc /Ibuild\obj
set CORE=src\core\log.cpp src\core\recorder.cpp src\core\zip.cpp src\core\pack.cpp src\core\config.cpp src\net\transport.cpp src\net\connection.cpp src\net\endpoint.cpp src\net\probe.cpp src\net\steam.cpp
set SIM=src\sim\session.cpp src\sim\net_detail.cpp src\sim\systems\clock_system.cpp src\sim\systems\ready_system.cpp src\sim\systems\transform_system.cpp src\sim\systems\chat_system.cpp src\sim\systems\file_transfer.cpp src\sim\systems\order_system.cpp src\sim\systems\number_system.cpp src\sim\systems\shot_system.cpp src\sim\systems\hit_system.cpp src\sim\systems\damage_system.cpp src\sim\systems\state_system.cpp src\sim\systems\seat_system.cpp src\sim\systems\pose_system.cpp src\sim\systems\sight_system.cpp src\sim\systems\endgame_system.cpp src\sim\systems\ground_system.cpp src\sim\systems\mapobj_system.cpp src\sim\systems\fire_system.cpp src\sim\systems\trench_system.cpp src\sim\systems\stats_system.cpp src\sim\systems\lobby_system.cpp src\sim\systems\operation_system.cpp src\sim\systems\drift_system.cpp src\sim\systems\report_system.cpp src\sim\report.cpp src\sim\unit_log.cpp src\sim\battle_setup.cpp src\sim\force.cpp src\sim\systems\force_system.cpp src\sim\opsave.cpp src\ui\ui.cpp src\ui\game_font.cpp src\sim\numbers.cpp src\game\battle_file.cpp src\game\layout_check.cpp
set ENGINE=src\engine\gamedb.cpp src\engine\patterns.cpp src\engine\crash_dump.cpp src\engine\update_check.cpp src\engine\plugin.cpp src\hook\hooks.cpp src\game\engine_world.cpp src\engine\engine_orders.cpp src\engine\engine_shots.cpp src\engine\engine_hits.cpp src\engine\engine_damage.cpp src\engine\engine_state.cpp src\engine\engine_seats.cpp src\engine\engine_poses.cpp src\engine\engine_sight.cpp src\engine\engine_endgame.cpp src\engine\engine_commander.cpp src\engine\engine_unit_log.cpp src\engine\engine_ground.cpp src\engine\engine_mapobj.cpp src\engine\engine_fires.cpp src\engine\engine_trench.cpp src\engine\engine_stats.cpp src\engine\steam_api.cpp src\engine\engine_menu.cpp src\engine\engine_force.cpp src\engine\engine_clock.cpp src\engine\engine_operation.cpp src\engine\game_shell.cpp src\ui\overlay_d3d.cpp src\ui\input.cpp

if /i "%1"=="asan" goto asan

echo [1/4] basic_network.codelib
cl %FLAGS% /LD /Fobuild\obj\ %CORE% %SIM% %ENGINE% /link /OUT:build\basic_network.codelib /IMPLIB:build\obj\basic_network.lib ws2_32.lib bcrypt.lib user32.lib gdi32.lib winhttp.lib || exit /b 1

echo [2/4] frontlink_tests.exe
cl %FLAGS% /Fobuild\obj\ %CORE% %SIM% src\engine\gamedb.cpp src\engine\patterns.cpp src\engine\crash_dump.cpp src\engine\update_check.cpp tests\tests.cpp /link /OUT:build\frontlink_tests.exe ws2_32.lib bcrypt.lib winhttp.lib psapi.lib || exit /b 1

echo [3/4] make_patterns.exe
cl %FLAGS% /Fobuild\obj\ src\core\log.cpp src\core\recorder.cpp src\core\config.cpp src\engine\patterns.cpp tools\make_patterns.cpp /link /OUT:build\make_patterns.exe || exit /b 1

rem the overlay's screens drawn to PNG files: build\ui_preview.exe <game folder> <out folder>
echo [4/4] ui_preview.exe
cl %FLAGS% /Fobuild\obj\ src\core\log.cpp src\core\recorder.cpp src\ui\ui.cpp src\ui\game_font.cpp tools\ui_preview.cpp /link /OUT:build\ui_preview.exe gdiplus.lib user32.lib || exit /b 1

if /i "%1"=="notest" exit /b 0
echo.
build\frontlink_tests.exe
exit /b %errorlevel%

:asan
rem every read and write checked: the fuzzing in the tests finds out-of-bounds reads this way (slower, about 3x)
if not exist build\asan mkdir build\asan
cl %FLAGS% /bigobj /fsanitize=address /Zi /Fobuild\asan\ /Fdbuild\asan\ %CORE% %SIM% src\engine\gamedb.cpp src\engine\patterns.cpp src\engine\crash_dump.cpp src\engine\update_check.cpp tests\tests.cpp /link /OUT:build\asan\frontlink_tests.exe ws2_32.lib bcrypt.lib winhttp.lib psapi.lib || exit /b 1
build\asan\frontlink_tests.exe
