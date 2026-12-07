# Issue tracker: GitHub

Issues and specs live in `txtsamu/diskos`, the fork. Do not use the upstream parent
`b0hemia/diskOS`: a bare `gh` call inside this clone resolves there because of the `upstream`
remote. `tools/gh-diskos` pins the fork for every command.

```sh
tools/gh-diskos list --state open
tools/gh-diskos view 42
tools/gh-diskos create --title "..." --body "..."
tools/gh-diskos sub 42 43
tools/gh-diskos block 43 44
tools/gh-diskos blockers 43
```

Triage labels are the five roles in `docs/agents/labels.json`; `tools/gh-diskos sync-labels`
creates any that are missing. Pull requests are **not** a request surface: do not route
requests through PRs.

## Wayfinding

The map is one issue with child issues as tickets.

- **Map**: label `wayfinder:map`; body holds Notes / Decisions-so-far / Fog.
- **Ticket**: a sub-issue of the map, labelled `wayfinder:research`, `wayfinder:prototype`,
  `wayfinder:grilling`, or `wayfinder:task`.
- **Frontier**: the map's open children, minus any with an open blocker or an assignee; first in
  map order wins.
- **Resolve**: comment the answer, close the ticket, then append a pointer to the map's
  Decisions-so-far.
