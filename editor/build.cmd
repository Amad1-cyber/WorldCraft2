@echo off
rem Builds WorldCraft2.exe into the folder above this one. Run from anywhere.
setlocal
pushd "%~dp0.." || exit /b 1
if not defined VCToolsInstallDir (
    for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "AC1MOD_VS=%%I"
    if not defined AC1MOD_VS (
        echo Install Visual Studio Build Tools with the Desktop development with C++ workload.
        popd
        exit /b 1
    )
)
if defined AC1MOD_VS (
    set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
    call "%AC1MOD_VS%\VC\Auxiliary\Build\vcvars64.bat" || (popd & exit /b 1)
)
if not exist editor\build mkdir editor\build
rc /nologo /fo editor\build\editor.res editor\editor.rc || (popd & exit /b 1)
cl /nologo /std:c17 /utf-8 /W4 /WX /wd4100 /wd4201 /wd4204 /wd4221 /wd4127 /wd4244 /wd4267 /wd4505 /wd4189 /O2 /MT /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /D_WIN32_WINNT=0x0A00 /D_CRT_SECURE_NO_WARNINGS /Fo:editor\build\ editor\main.c editor\world.c editor\db.c editor\mesh.c editor\view.c editor\terrain.c editor\scenery.c editor\tools.c editor\ui.c editor\panels.c editor\cmd.c editor\game.c editor\login.c editor\worlds.c editor\export.c editor\record.c editor\selftest.c editor\worldgen.c editor\newworld.c editor\server.c dat.c editor\build\editor.res /Fe:WorldCraft2.exe /link /SUBSYSTEM:WINDOWS /MANIFEST:NO user32.lib gdi32.lib comctl32.lib comdlg32.lib shell32.lib ole32.lib opengl32.lib glu32.lib dwmapi.lib uxtheme.lib bcrypt.lib advapi32.lib mfplat.lib mfreadwrite.lib mfuuid.lib strmiids.lib iphlpapi.lib ws2_32.lib
set "RESULT=%errorlevel%"
popd
exit /b %RESULT%
