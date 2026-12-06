@echo off
rem Double-click launcher for the dev build: runs tools\run\play.ps1 (default profile xc1de, config\profiles\xc1de.ini).
rem Extra arguments are passed through, e.g.  tools\run\play.cmd -Fps 30   or   tools\run\play.cmd -Headless -Seconds 40
rem See tools\run\play.ps1 for every option.
setlocal
pwsh -NoProfile -NoExit -ExecutionPolicy Bypass -File "%~dp0play.ps1" %*
