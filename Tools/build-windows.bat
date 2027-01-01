@echo off
rem Builds the Windows version of the game. Double-click it on a Windows PC.
rem The finished game ends up in Packaged\Windows.
rem Needs Unreal Engine 5.8 and Visual Studio with the workload "Game development with C++".
setlocal
cd /d "%~dp0.."
set "ROOT=%CD%"

set "ENGINE=%~1"
if not defined ENGINE for /f "tokens=2,*" %%A in ('reg query "HKLM\SOFTWARE\EpicGames\Unreal Engine\5.8" /v InstalledDirectory 2^>nul ^| find "InstalledDirectory"') do set "ENGINE=%%B"
if not defined ENGINE set "ENGINE=%ProgramFiles%\Epic Games\UE_5.8"
if not exist "%ENGINE%\Engine\Build\BatchFiles\RunUAT.bat" goto noengine

rem Without Git LFS the city is only a tiny text file.
set "SIZE=0"
for %%F in ("%ROOT%\Content\Maps\District.umap") do set "SIZE=%%~zF"
if not defined SIZE set "SIZE=0"
if %SIZE% LSS 1000 goto nocity

echo Building with %ENGINE%
echo The first time can take a few hours.
call "%ENGINE%\Engine\Build\BatchFiles\RunUAT.bat" BuildCookRun "-project=%ROOT%\NeonDistrict.uproject" -noP4 -utf8output -platform=Win64 -clientconfig=Shipping -build -cook -stage -pak -prereqs -archive "-archivedirectory=%ROOT%\Packaged"
if errorlevel 1 goto failed

echo.
echo Done. The game is in %ROOT%\Packaged\Windows
pause
exit /b 0

:noengine
echo Unreal Engine 5.8 wasn't found. Install it with the Epic Games Launcher,
echo or give its folder: Tools\build-windows.bat "D:\Epic Games\UE_5.8"
pause
exit /b 1

:nocity
echo The city isn't in Content\Maps. Git LFS stores it. Get it with: git lfs pull
pause
exit /b 1

:failed
echo.
echo The build failed. The lines above say why.
pause
exit /b 1
