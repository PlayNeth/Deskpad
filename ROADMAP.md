# Deskpad roadmap

What's planned, roughly in order. Done items move to the release notes.

## Planned

- **Run isolated (Xnamespace):** waiting for XLibre to let namespaces be set up while X is running.
- **A lock screen that can't be got around by killing it:** today, when the lock screen's program dies, the one that watches
  over it locks again at once; with both killed, the screen is left unlocked. From XFixes 6.1 on (XLibre 25.3, X.Org 26.1) a
  program can ask the X server to end the whole session should it be disconnected. An option in Control Panel, off to begin
  with: whatever's open and not saved is lost with it, and the server must allow it (`Option "AllowForceTerminate" "true"` in
  `ServerFlags`). It's for the watching one to ask, not the lock screen's, and to take back on unlocking, before it ends.
