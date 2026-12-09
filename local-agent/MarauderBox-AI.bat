@echo off
title MarauderBox AI
cd /d C:\MarauderBox
set OLLAMA_API_BASE=http://127.0.0.1:11434
echo ================================================================
echo   MarauderBox AI
echo   Just type what you want in plain English, for example:
echo     bump the version to 1.3.3
echo     add the MAC prefix AA:BB:CC as a Ring camera
echo   After it edits, it builds a V8 bin automatically into
echo   C:\marauderbox-bins . Then you flash that bin.
echo.
echo   (Ollama must be running. If it says it cannot connect,
echo    open Ollama from the Start menu first.)
echo   To quit: type /quit   To stop a runaway reply: press Ctrl+C
echo ================================================================
echo.
py -m aider ^
  --model ollama_chat/marauderbox-coder ^
  --read local-agent\MARAUDERBOX_BUILD_BRIEF.md ^
  --no-auto-lint ^
  --auto-test ^
  --test-cmd "powershell -ExecutionPolicy Bypass -File C:\MarauderBox\local-agent\build.ps1 V8"
echo.
pause
