#!/usr/bin/env python3
"""After a PR is created or edited, make the agent read the raw body back:
the server may append text that no pre-call hook can see."""
import json
import re
import sys

data = json.load(sys.stdin)
tool = data.get("tool_name", "")
command = data.get("tool_input", {}).get("command", "")
if tool == "Bash" and not re.search(r"\bgh\s+(pr\s+(create|edit)|api\b.*pulls)", command):
    sys.exit(0)
print(json.dumps({
    "hookSpecificOutput": {
        "hookEventName": "PostToolUse",
        "additionalContext": (
            "Read the PR's raw body back (gh api repos/OWNER/REPO/pulls/N, "
            "field body). If it holds a link, an HTML comment, an invisible "
            "character or an attribution line, update the body without it "
            "and read it back again. The plain footer the server appends is "
            "left as it is."
        ),
    }
}))
