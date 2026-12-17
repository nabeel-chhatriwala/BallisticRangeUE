# Range assistant

Open **Shift+C** while playing. Click a model or use **F6** and **Shift+F6** to move through the list. The chat also accepts these local commands.

| Command | Selection |
| --- | --- |
| `/model default` | Claude Code using the project and CLI defaults |
| `/model haiku-5.5` | Claude Haiku 5.5 |
| `/model sonnet` | Claude Sonnet 5.5 |
| `/model opus` | Claude Opus 5.5 |
| `/model deepseek` | Refuseless DeepSeek V4.1 Flash 1214, `refuseless/deepseek-v4.1-flash-abliterated` |

Use `/status` to check the active model and bridge. Selecting a different model starts a new conversation. It stays selected across map changes until you exit the game. Use `/cancel` or wait for pending requests before changing models. The Unreal console accepts `ask.model haiku` and `ask.model deepseek` too.

## Install in WSL

Use Python 3.10 or newer. From the project directory in WSL, run

```bash
mkdir -p "$HOME/tools/bin"
install -m 755 Tools/Ask/{br-ask-bridge,br-game,br-live} "$HOME/tools/bin/"
install -m 644 Tools/Ask/br_ask_deepseek.py "$HOME/tools/bin/"
python3 Tools/Ask/test_br_ask_bridge.py
```

The game passes the project directory to the bridge on startup. For manual use from another directory, set `BR_PROJECT` to the WSL project path. The bridge uses `Saved/BRLive/ask` for local requests, replies and cancellation. Keep that folder private.

* Claude requires Claude Code on the WSL path and a Claude subscription login. Check it with `~/tools/bin/br-ask-bridge --check-auth --project "$PWD"` from the project directory.
* DeepSeek uses the `refuseless` API credential from the local OpenCode login in WSL. It sends prompts, game context and tool results to `api.refuseless.com` using that account. Provider charges and access limits may apply. It retains recent turns in memory and supports selected console commands and JSON/Lua editing under `Config/BRData`. Screenshots are unavailable on this route.

Keep credentials out of project files. Models can change live game data. Review edits in Git. Use `Config/BRData/ask.json` for the shortcut, bridge path and UI settings. The offline tests use temporary projects and simulated providers.
