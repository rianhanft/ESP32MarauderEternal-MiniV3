@echo off
title MarauderBox AI
cd /d C:\MarauderBox
set OLLAMA_API_BASE=http://127.0.0.1:11434

REM ==== change these two lines to switch model or board ====
set MODEL=ollama_chat/huihui_ai/qwen2.5-coder-abliterate:7b
set BOARD=V8
REM  Model: use :14b for a smarter coder (fits your 3060), or the stock
REM         ollama_chat/qwen2.5-coder:7b if the abliterated build codes worse.
REM  Board: PANCAKE | V8 | MINI_V3 | WS_C5_35 | TDONGLE_C5
REM =========================================================

echo ================================================================
echo   MarauderBox AI   (model: %MODEL%,  board: %BOARD%)
echo   Just type what you want in plain English, for example:
echo     bump the version to 1.3.3
echo     add the MAC prefix AA:BB:CC as a Ring camera
echo   After it edits, it builds a %BOARD% bin automatically into
echo   C:\marauderbox-bins . Then you flash that bin.
echo.
echo   For a shippable .zip of the bins, run in another window:
echo     powershell -ExecutionPolicy Bypass -File local-agent\package.ps1 %BOARD%
echo.
echo   (Ollama must be running. If it says it cannot connect,
echo    open Ollama from the Start menu first.)
echo   To quit: type /quit   To stop a runaway reply: press Ctrl+C
echo ================================================================
echo.
py -m aider ^
  --model %MODEL% ^
  --read local-agent\MARAUDERBOX_BUILD_BRIEF.md ^
  --no-auto-lint ^
  --auto-test ^
  --test-cmd "powershell -ExecutionPolicy Bypass -File C:\MarauderBox\local-agent\build.ps1 %BOARD%"
echo.
pause
