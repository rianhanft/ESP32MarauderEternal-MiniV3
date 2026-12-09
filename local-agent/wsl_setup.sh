#!/usr/bin/env bash
# One-shot setup for the MarauderBox local build agent, inside WSL/Ubuntu.
# Run from the repo root:   bash local-agent/wsl_setup.sh
# Safe to re-run if something failed partway.

echo "== 1/6 system packages =="
sudo apt-get update
sudo apt-get install -y git curl zstd unzip python3-pip pipx
pipx ensurepath >/dev/null 2>&1 || true

echo "== 2/6 Ollama =="
if ! command -v ollama >/dev/null 2>&1; then
  curl -fsSL https://ollama.com/install.sh | sh
fi
if ! command -v ollama >/dev/null 2>&1; then
  echo "!! Ollama did not install. Stop and tell Claude."; exit 1
fi
ollama --version

echo "== 3/6 start the Ollama server =="
if ! curl -s http://127.0.0.1:11434/api/tags >/dev/null 2>&1; then
  nohup ollama serve >/tmp/ollama.log 2>&1 &
  sleep 5
fi

echo "== 4/6 pull the model (LARGE download, one time) =="
ollama pull huihui_ai/qwen3.5-abliterated:9b || { echo "!! model pull failed"; exit 1; }

echo "== 5/6 create the agent model + install Aider =="
ollama create marauderbox-coder -f local-agent/Modelfile \
  || { echo "!! model create failed (is local-agent/Modelfile present?)"; exit 1; }
pipx install aider-chat 2>/dev/null || pipx upgrade aider-chat 2>/dev/null || true

echo "== 6/6 build toolchain + test build (SLOW, one time) =="
bash local-agent/setup_toolchain.sh || { echo "!! toolchain/test build failed"; exit 1; }

echo
echo "=========================================================="
echo " SETUP COMPLETE."
echo
echo " Start the agent any time with these TWO lines:"
echo
echo "   export OLLAMA_API_BASE=http://127.0.0.1:11434"
echo "   ~/.local/bin/aider --model ollama_chat/marauderbox-coder --read local-agent/MARAUDERBOX_BUILD_BRIEF.md"
echo "=========================================================="
