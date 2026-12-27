---
title: Playground
linkTitle: Playground
tags: [getting-started, playground]
weight: 50
---

## What the playground is {#overview}

**The playground** is an interactive web page where you can write TrustLang code
right in the browser and immediately see the transpilation result in C++.
It is a "live" example of the language with a built-in editor and syntax highlighting, a list of examples to pick,
diagnostic output, cross-navigation between the code and C++, and a button to download the resulting build archive.

## Links to the playground state (URL parameters) {#url-params}

The playground page can be opened directly in a particular state by passing optional parameters
in the URL (query string). All parameters are optional and without `line` the cursor position does not change:

- `file=<example file name>` — pick a predefined file from the list of examples (combo box);
- `win=src|cppt` — the window where the cursor is placed (`src` — the Trust source code, `cppt` —
  the generated C++; default is `src`);
- `line=<n>`, `col=<m>` — cursor position (1-based lines/columns; `col` defaults to 1);
- `toLine=<n>`, `toCol=<m>` — end of the selection range (if set — selection
  from `line:col` to `toLine:toCol`, otherwise just placing the cursor).

**Copying a link**: when navigating lines, the status line at the bottom of the page
shows the range (`→ cpp: N` / `→ trust: N`) and a "🔗 copy link" link,
clicking which copies to the clipboard the URL of the current playground state (selected file,
window and cursor position/selection), so it can be shared.

## Playground status line {#status-line}

The page itself computes nothing — it sends the code to the **router/balancer**
(playground), which distributes the transpilation task to a free **worker node
(worker)**, and that node performs the Trust → C++ transpilation; the result is returned to the balancer and shown in the browser page.

At the bottom of the page a permanent indicator of the connection to the balancer is shown:

- 🟢 **balancer online · workers: N** — connected, workers are active;
- 🟠 **balancer online · no workers** — connected, but no free workers;
- 🔴 **no connection to the balancer** — the balancer is unavailable (network failure or the balancer is stopped).

## Running your own worker {#worker}

You can help the project and run your own worker node in a few minutes. You need:

- A Linux server (VPS) with `systemd` and the ability to make an outgoing TCP connection to the balancer (ordinary internet).
- A `trust-lang-*.tar.gz` distribution or `deb` packages `trust-lang-<major>` + `trust-playground-<major>` (the node and `trust-lsp`).
- A worker token (64 hex characters) — issued by the administrator.

## The playground works as a three-tier scheme {#architecture}

```
browser (static page)
        │  POST /run, GET /health, POST /download
        ▼
balancer (playground)
        │  worker registry, request queue, rate-limit, statistics
        ▼
worker nodes                     ←  connect themselves (outgoing connection),
        │                            reverse long-poll for tasks
        ▼
   trust-lsp --json             ← (local Trust → C++ execution)
```

Key features:

- The **router/balancer** does no computation — it only accepts requests, keeps the worker
  registry and dispatches tasks. It listens locally (`127.0.0.1`); nginx exposes it over HTTPS.
- **Workers** connect to the balancer themselves (outgoing connection — double NAT is not a problem),
  register with a token and transpile in an isolated subprocess with limits on memory, time and output size.
- If there are no free workers, the balancer answers "no workers" with a link to this instruction.

### Steps {#steps}

1. **Get an access token** from the project administrator (<admin@trust-lang.net>). The worker authenticates with this token.

2. **Install the distribution**:
   - from `.deb` packages (the node is a separate package `trust-playground-<major>`):
     ```sh
     sudo apt install ./trust-lang-<major>_*.deb ./trust-playground-<major>_*.deb
     ```
     then set the token in `/etc/trust-playground/trust-playground.conf` (`worker.token=...`) and enable the service:
     ```sh
     sudo systemctl enable --now trust-playground
     ```
   - or from the `trust-lang-*.tar.gz` archive: unpack it and run the script from the distribution
     (it sets up the `trust-playground` systemd service against the distribution binaries without copying anything):
     ```sh
     sudo <unpacked>/lib/trust-lang-<major>/share/playground/trust-playground-service.sh --token <TOKEN>
     ```
     Service logs: `journalctl -u trust-playground -f`. Removal: the same script with `--uninstall`
     (check the plan without changes: `--dry-run`).

3. **Or run without a service** (no root, for a local check): the binary reads settings from
   `trust-playground.conf` next to itself or from command-line options:
   ```sh
   ./trust-playground --token <TOKEN> --lsp /path/to/trust-lsp
   ```
   Then the message `settings saved to ./trust-playground.conf as defaults` appears, and
   next time `./trust-playground` is enough.
