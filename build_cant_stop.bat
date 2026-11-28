@echo off
setlocal
cd /d "%~dp0"

where cl.exe >nul 2>nul || (echo cl.exe not found - use the x64 Native Tools prompt & exit /b 1)
where rc.exe >nul 2>nul || (echo rc.exe not found & exit /b 1)

rem Resources
rc /nologo /fo you_cant_stop_this.res you_cant_stop_this.rc
if errorlevel 1 (echo RC FAILED & exit /b 1)

rem DLL and map
cl /nologo /LD /O2 /EHsc /W4 /w14459 you_cant_stop_this.cpp ^
   you_cant_stop_this.res ^
   /link /OUT:you_cant_stop_this.dll /MAP:you_cant_stop_this.map
if errorlevel 1 (echo BUILD FAILED & exit /b 1)

del /q you_cant_stop_this.obj you_cant_stop_this.exp ^
       you_cant_stop_this.lib you_cant_stop_this.res 2>nul

echo.
echo Built you_cant_stop_this.dll
exit /b 0
