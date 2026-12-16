@echo off
rem Runs the Portal 2 PS4 installer with the Python installed on this PC (the release .exe needs none).
setlocal
set "HERE=%~dp0"
for %%P in (py python) do (
  %%P --version >nul 2>&1 && ( %%P "%HERE%portal2_ps4_install.py" %* & goto :end )
)
echo Python 3 was not found. Use Portal2-PS4-Installer-Windows.exe from the Releases page,
echo or install Python from https://www.python.org/downloads/ and run this file again.
:end
pause
