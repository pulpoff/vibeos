# A coding agent for vibeos-devd: how devd installs it, signs it in and starts it on a project, as data (the keys are
# in vibeos-devd's devd-profiles.h, and in docs/developer/agents.md). Never a key: the agent keeps its own sign-in, in
# its own home (~/ here), ~/.local/share/vibeos/agents/<id>, which is devd's. The agent never runs outside the
# developer sandbox, not even to install it or sign in.
[Profile]
Name=Codex
Agent=Codex
Provider=OpenAI
Disclosure=Codex sends what you ask, and the files of the project it works on, to OpenAI, under your own ChatGPT account. OpenAI's terms and privacy policy apply.
Install=Installs Codex with OpenAI's own installer (chatgpt.com/codex/install.sh, which checks the SHA-256 of what it downloads), in a folder of its own. Nothing else of yours is touched.
SignIn=Signs in to your ChatGPT account in the browser; the page hands the sign-in back to Codex by itself.
InstallWhat=Codex, OpenAI's coding agent: one program and its helpers, about 450 MB
InstallFrom=OpenAI's own installer, chatgpt.com/codex/install.sh, which checks the SHA-256 of what it downloads
# OpenAI's standalone installer: ~/.local/bin/codex, a link into ~/.codex/packages/standalone/, the musl build with
# what it needs beside it. Running it again updates it.
Installer=/bin/bash;-c;set -o pipefail\; curl -fsSL https://chatgpt.com/codex/install.sh | sh;
Program=~/.local/bin/codex
ProgramDirs=~/.codex/packages;~/.local/bin;
# "codex login": a browser sign-in that comes back to localhost:1455 (the sandbox shares the phone's network); the
# sign-in is kept in ~/.codex/auth.json (the file store, Codex's default)
SignInArguments=-c;cli_auth_credentials_store="file";login;
SignedIn=~/.codex/auth.json;
# the sign-in page comes back to codex on localhost:1455 by itself: nothing to paste
SignInDomains=openai.com;chatgpt.com;
SignInCode=false
# exec: one prompt, no questions. The session's sandbox is the boundary, so Codex's own (bubblewrap again, inside
# it) is off; the MCP server is this session's, required to start; the sign-in is read from ~/.codex.
Arguments=exec;--skip-git-repo-check;--sandbox;danger-full-access;-c;approval_policy="never";-c;cli_auth_credentials_store="file";-c;mcp_servers.vibeos.command="{mcp-server}";-c;mcp_servers.vibeos.required=true;{prompt};
ContinueArguments=exec;--skip-git-repo-check;--sandbox;danger-full-access;-c;approval_policy="never";-c;cli_auth_credentials_store="file";-c;mcp_servers.vibeos.command="{mcp-server}";-c;mcp_servers.vibeos.required=true;resume;--last;{prompt};
