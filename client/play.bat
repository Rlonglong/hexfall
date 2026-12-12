@echo off
rem Hex Fall for Windows: asks where the server is, then starts the game.
rem The server prints its address when it starts (join ... with --host ADDRESS).
cd /d "%~dp0"
set HOST=
set PORT=8080
set PLAYER=%USERNAME%
set /p HOST=Server address: 
set /p PORT=Port [8080]: 
set /p PLAYER=Your name [%USERNAME%]: 
hexfall-client.exe --host %HOST% --port %PORT% --name "%PLAYER%"
pause
