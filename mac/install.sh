#!/bin/bash
# Installs the desk agent for this user and starts it (now and at every login).
# Run again after changing something. Remove with: ./install.sh remove
set -euo pipefail
cd "$(dirname "$0")"
NAME=local.desk-agent
DIR="$HOME/Library/Application Support/desk-agent"   # not in Downloads: macOS blocks background programs there
PLIST="$HOME/Library/LaunchAgents/$NAME.plist"
LOG="$HOME/Library/Logs/desk-agent.log"

if [ "${1:-}" != remove ]; then
  [ -f config.json ] || cp config.example.json config.json
  PYTHONDONTWRITEBYTECODE=1 /usr/bin/python3 -c "import settings" || { echo "config.json has a mistake, see the last line above. Nothing was changed."; exit 1; }
fi
launchctl bootout "gui/$(id -u)/$NAME" 2>/dev/null || true
if [ "${1:-}" = remove ]; then rm -f "$PLIST"; echo "Removed from login. Files are still in: $DIR"; exit; fi

mkdir -p "$DIR/actions" "$HOME/Library/LaunchAgents"
cp desk_agent.py settings.py claude_chats.py config.json "$DIR/"
cp actions/*.py "$DIR/actions/"
swiftc -O -o "$DIR/teams_mic" teams_mic.swift
swiftc -O -o "$DIR/claude_front" claude_front.swift
cat > "$PLIST" <<XML
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>Label</key><string>$NAME</string>
  <key>ProgramArguments</key><array><string>/usr/bin/python3</string><string>$DIR/desk_agent.py</string></array>
  <key>EnvironmentVariables</key><dict><key>PATH</key><string>/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin</string></dict>
  <key>RunAtLoad</key><true/>
  <key>KeepAlive</key><true/>
  <key>ProcessType</key><string>Background</string>
  <key>StandardOutPath</key><string>$LOG</string>
  <key>StandardErrorPath</key><string>$LOG</string>
</dict></plist>
XML
sleep 1
launchctl bootstrap "gui/$(id -u)" "$PLIST"
echo "Desk agent is running. Log: $LOG"
