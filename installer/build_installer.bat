@echo off
rem Builds the FrontLink installer: installer\build\FrontLinkSetup.exe (one exe, .NET Framework 4.x, no other files).
rem Uses the C# compiler that comes with Windows' .NET Framework 4 (also on GitHub Actions windows-latest).
rem The exe carries release.json's version and repository (where it downloads releases from) and app.manifest.
setlocal EnableExtensions
set "HERE=%~dp0"
set "CSC=%WINDIR%\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
if not exist "%CSC%" set "CSC=%WINDIR%\Microsoft.NET\Framework\v4.0.30319\csc.exe"
if not exist "%CSC%" (
  echo csc.exe of the .NET Framework 4 was not found.
  exit /b 1
)
if not exist "%HERE%build\" mkdir "%HERE%build" || exit /b 1
set "REL=%HERE%..\release.json"
set "VER=0.0.0"
set "REPO=OWNER/FrontLink"
if exist "%REL%" for /f "usebackq delims=" %%v in (`powershell -NoProfile -Command "(Get-Content -Raw '%REL%' | ConvertFrom-Json).version"`) do set "VER=%%v"
if exist "%REL%" for /f "usebackq delims=" %%v in (`powershell -NoProfile -Command "(Get-Content -Raw '%REL%' | ConvertFrom-Json).repo"`) do set "REPO=%%v"
rem (GitHub Actions: the repository the workflow runs in, whatever release.json says)
if defined GITHUB_REPOSITORY set "REPO=%GITHUB_REPOSITORY%"
if "%REPO%"=="OWNER/FrontLink" echo warning: release.json's "repo" is still OWNER/FrontLink - the installer will find no releases
> "%HERE%build\BuildInfo.cs" (
  echo // made by build_installer.bat from release.json
  echo using System.Reflection;
  echo [assembly: AssemblyVersion^("%VER%.0"^)]
  echo [assembly: AssemblyFileVersion^("%VER%.0"^)]
  echo [assembly: AssemblyInformationalVersion^("%VER%"^)]
  echo [assembly: AssemblyTitle^("FrontLink Setup"^)]
  echo [assembly: AssemblyProduct^("FrontLink"^)]
  echo namespace FrontLinkSetup { public static class BuildInfo { public const string Version = "%VER%"; public const string Repo = "%REPO%"; } }
)
"%CSC%" /nologo /target:winexe /platform:anycpu /optimize+ /warnaserror- /utf8output ^
  /out:"%HERE%build\FrontLinkSetup.exe" /win32manifest:"%HERE%app.manifest" ^
  /r:System.dll /r:System.Core.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll ^
  /r:System.Web.Extensions.dll /r:System.IO.Compression.dll /r:System.IO.Compression.FileSystem.dll ^
  "%HERE%src\*.cs" "%HERE%build\BuildInfo.cs"
if errorlevel 1 (
  echo Build FAILED.
  exit /b 1
)
rem the installer's tests: the same sources (without the window and the command line) on fake game folders
"%CSC%" /nologo /out:"%HERE%build\installer_tests.exe" /r:System.dll /r:System.Core.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll ^
  /r:System.Web.Extensions.dll /r:System.IO.Compression.dll /r:System.IO.Compression.FileSystem.dll ^
  "%HERE%src\Azcf.cs" "%HERE%src\Game.cs" "%HERE%src\Installer.cs" "%HERE%src\Json.cs" "%HERE%src\Progpack.cs" "%HERE%src\Release.cs" "%HERE%src\Support.cs" ^
  "%HERE%build\BuildInfo.cs" "%HERE%tests\installer_tests.cs" || exit /b 1
if exist "%HERE%build\testgames" rmdir /s /q "%HERE%build\testgames"
mkdir "%HERE%build\testgames" || exit /b 1
"%HERE%build\installer_tests.exe" "%HERE%build\testgames" || (
  echo Installer tests FAILED.
  exit /b 1
)
echo Built "%HERE%build\FrontLinkSetup.exe" (version %VER%, releases of %REPO%)
exit /b 0
