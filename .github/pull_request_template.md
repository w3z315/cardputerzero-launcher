## What and why

<!-- One or two sentences. Link the issue if there is one: "Fixes #12". -->

## Screenshots

<!--
Required when the PR changes anything on the screen: layout, colours, text, hints, a new
screen or state. Show the same screen before and after. Not needed for changes that are
invisible (packaging, docs, refactoring with identical output).

On a PC:  make && tools/screenshot.py after.png <keys…>
          (render "before" from main the same way; see CONTRIBUTING.md)
On a device: fn+J saves to ~/Pictures/Screenshots/.

CI also renders a fixed tour of screens and lists those that changed in the job summary.
-->

| Before | After |
|---|---|
|  |  |

## Testing

<!-- What you ran, and where. Be explicit about what was NOT tested. -->

- [ ] `make` builds without new warnings
- [ ] `python3 tools/check_chars.py` passes (needed when UI text changed)
- [ ] `--layout-check` and `--hint-check` report no problems (CI runs both)
- [ ] Tried on a real CardputerZero (say which build/OS image), or: not tested on a device

## Notes

<!-- Anything a reviewer should know: behaviour changes, new settings, config migration,
     follow-ups. Delete if empty. If a coding agent wrote most of this, say so here. -->
