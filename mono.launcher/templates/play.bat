@echo off
rem Open this game in Atomic.
rem
rem Copy this file into a game folder, next to its .agame or .aworld
rem file, and double-click it. It finds the Atomic launcher - beside the
rem game first, then where the installer puts it - and opens the game in
rem it. The launcher starts the client with the file already chosen, so
rem nothing else has to be set up.
rem
rem The game needs the Atomic runtime installed. If no launcher or client
rem turns up, install one from a release: the installer, or the client
rem archive on its own.

setlocal EnableDelayedExpansion

set "here=%~dp0"

rem Exactly one game file, the same rule the launcher applies to a folder.
set "game="
for %%f in ("%here%*.agame" "%here%*.aworld") do (
	if exist "%%~ff" (
		if defined game (
			echo More than one game file in %here% - keep one, or open the launcher and pick.
			exit /b 1
		)
		set "game=%%~ff"
	)
)
if not defined game (
	echo No .agame or .aworld file in %here%.
	exit /b 1
)

rem Beside the game first (a runtime dropped in with it), then the places
rem the installer uses, then anything on PATH.
set "launcher="
for %%p in ("%here%launcher.exe" "%here%..\launcher\launcher.exe" "%USERPROFILE%\.atomic\launcher\launcher.exe" "%USERPROFILE%\.atomic\client\client.exe") do (
	if exist "%%~fp" (
		set "launcher=%%~fp"
		goto found
	)
)
for %%n in (launcher client) do (
	where %%n >nul 2>nul && set "launcher=%%n" && goto found
)
echo Atomic is not installed. Get the launcher or the client from a release first.
exit /b 1

:found
start "" "%launcher%" "%game%"
endlocal
