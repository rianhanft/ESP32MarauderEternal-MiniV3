# Local MarauderBox build agent — setup (Ollama + Aider)

Goal: a local, offline agent that edits the MarauderBox C++ source and compiles
flashable `.bin` files. The model does NOT make bins — it edits code and runs the
toolchain. Model: `huihui_ai/qwen3.5-abliterated:9b` on an RTX 3060 (12 GB).

## 1. Install the toolchain (once, needs network)

From the repo root:

```bash
bash local-agent/setup_toolchain.sh
```

This installs arduino-cli + ESP32 core 3.3.4 and does a test build. After this,
builds run fully offline.

## 2. Build the agent model (bakes in the system prompt + big context)

Ollama defaults to a tiny 2048-token context, which is useless for code. The
`Modelfile` fixes that and bakes in the project rules:

```bash
ollama create marauderbox-coder -f local-agent/Modelfile
```

Now you have a `marauderbox-coder` model with 16k context and the MarauderBox
rules baked in.

## 3. Drive it with Aider (the coding agent)

Aider handles the edit -> build -> read-errors -> fix loop and only feeds the
model the relevant code (critical, because the files are huge).

```bash
export OLLAMA_API_BASE=http://127.0.0.1:11434
cd /path/to/ESP32MarauderEternal-MiniV3
aider --model ollama_chat/marauderbox-coder \
      --read local-agent/MARAUDERBOX_BUILD_BRIEF.md
```

Notes:
- Use the `ollama_chat/` prefix (works better than `ollama/` for chat models).
- `--read local-agent/MARAUDERBOX_BUILD_BRIEF.md` gives it the project brief as
  read-only reference (it ships in the repo under `local-agent/`).
- In Aider, add only the file(s) you're working on with `/add firmware/Marauder/<file>`
  — don't add the whole tree; context is limited.
- Let Aider run the build: `/run scripts/build.sh V8 build/v8` and paste errors
  back, or configure it to run automatically.

## 4. The loop you (or the agent) follow every change

1. Describe one small task (e.g. "add an OUI to the Amazon table").
2. Agent edits the relevant file section.
3. `scripts/build.sh V8 build/v8`  (and MINI_V3 if needed).
4. If it fails to compile, paste the error; agent fixes; rebuild.
5. Verify the app image: `head -c1 build/v8/Marauder.ino.bin | od -An -tx1` → `e9`.
6. Flash `build/v8/Marauder.ino.bin` (OTA) or `...merged.bin` (full @ 0x0) and
   TEST ON HARDWARE. The model cannot verify behavior — only you can.

## 5. Reality check / tips

- A general 9B (non-coder) model is OK for mechanical edits (menu entries, OUI
  tables, version bumps) and running builds. It will struggle with deep changes
  across big files. If code quality is poor, pull a **Qwen2.5-Coder** abliterated
  variant from `huihui_ai` and rebuild the Modelfile `FROM` that — everything else
  stays the same.
- If the model emits `<think>...</think>` blocks (Qwen3 reasoning), that's normal;
  Aider handles it. You can reduce it by lowering temperature or, on Qwen3, adding
  `/no_think` behavior via the prompt if supported.
- If Ollama OOMs, lower `num_ctx` in the Modelfile (e.g. 8192) and recreate the
  model, or use a smaller quant of the model.
- Keep tasks small and test every bin. One validated build beats five blind ones.

## 6. Version bumps

On-screen version is three literals — update all: `Display.cpp` (main splash +
POOM splash) and `TDongleDisplay.cpp`. Current: 1.3.1.
