# A coding agent for vibeos-devd: how devd installs it, signs it in and starts it on a project, as data (the keys are
# in vibeos-devd's devd-profiles.h, and in docs/developer/agents.md). Never a key: the agent keeps its own sign-in, in
# its own home (~/ here), ~/.local/share/vibeos/agents/<id>, which is devd's. The agent never runs outside the
# developer sandbox, not even to install it or sign in.
[Profile]
Name=Claude Code
Agent=Claude Code
Provider=Anthropic
Disclosure=Claude Code sends what you ask, and the files of the project it works on, to Anthropic, under your own Claude account or Anthropic Console account. Anthropic's terms and privacy policy apply.
Install=Installs Claude Code with Anthropic's own installer (claude.ai/install.sh, which checks the SHA-256 of the program it downloads), in a folder of its own. Nothing else of yours is touched.
SignIn=Signs in to your Claude account in the browser. If the page shows a code instead of coming back by itself, paste the code into Vibe.
InstallWhat=Claude Code, Anthropic's coding agent: one program of about 300 MB
InstallFrom=Anthropic's own installer, claude.ai/install.sh, which checks the program's SHA-256
# Anthropic's native installer: ~/.local/bin/claude, a link to ~/.local/share/claude/versions/<version>, one program
# that needs nothing else. Running it again updates it.
Installer=/bin/bash;-c;set -o pipefail\; curl -fsSL https://claude.ai/install.sh | bash;
Program=~/.local/bin/claude
ProgramDirs=~/.local/share/claude;~/.local/bin;
# "claude auth login" signs in with a browser and reads a pasted code from its input; the sign-in is
# ~/.claude/.credentials.json
SignInArguments=auth;login;
SignedIn=~/.claude/.credentials.json;
# the sign-in page (claude.ai, or the Console's) and the code it may show instead of coming back by itself
SignInDomains=claude.ai;claude.com;anthropic.com;
SignInCode=true
# print mode: the prompt, the MCP server for this session only (none of the user's own), file edits accepted and the
# vibeos tools allowed without asking (no one is there to ask). --mcp-config and --allowedTools take several values,
# so the prompt comes before them.
Arguments=-p;{prompt};--mcp-config;{"mcpServers":{"vibeos":{"type":"stdio","command":"{mcp-server}"}}};--strict-mcp-config;--permission-mode;acceptEdits;--allowedTools;mcp__vibeos__*;
ContinueArguments=-c;-p;{prompt};--mcp-config;{"mcpServers":{"vibeos":{"type":"stdio","command":"{mcp-server}"}}};--strict-mcp-config;--permission-mode;acceptEdits;--allowedTools;mcp__vibeos__*;
# its program is read-only in a session (InstallAgent updates it); and nothing it does not need leaves the phone
Environment=DISABLE_AUTOUPDATER=1;CLAUDE_CODE_DISABLE_NONESSENTIAL_TRAFFIC=1;
