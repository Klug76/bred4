---
name: handoff
description: Create a new timestamped, read-only handoff snapshot for the current project so another session or a parallel task can resume the work. Use when the user types /handoff or asks for a handoff, baton pass, context transfer, or compact snapshot.
when_to_use: User says /handoff, "make a handoff", "hand off this task", "передай контекст", "сделай handoff", or asks for a compact state snapshot for another session or parallel task.
---

# Handoff

Create one **new temporary handoff file** for the current project. It is a compact context transfer for another session or a parallel task, not a log and not a durable record.

## Non-negotiable rules

- **Every invocation creates a new file.** Never edit, append to, rename, or delete an existing handoff. If a correction is needed, create another timestamped handoff.
- **Filename must contain local date and time:** `handoff-YYYY-MM-DD-HHmmss.md` (24-hour time, no colons because Windows forbids them in filenames). Example: `handoff-2026-12-12-153045.md`.
- **Default location:** `<project-root>/handoff/handoff-YYYY-MM-DD-HHmmss.md`. Create `handoff/` if missing. If that path already exists, use `-2`, `-3`, … before `.md`.
- **No overwrites and no `rm`.** If the project has a legacy single `handoff.md` (or `HANDOFF.md`), leave it untouched; write the timestamped file under `handoff/` instead.
- **Handoff is ephemeral.** Durable facts, decisions, and chronology belong in the project's memo/notes, per the project's `AGENTS.md`. Do not paste the handoff into memo automatically.
- **Receiving agent: treat a handoff as read-only.** Verify it against the repo and memo; memo wins on conflict. Persist new durable facts to memo. Do not edit the handoff; create a new one if a fresh snapshot is needed.
- **No secrets, tokens, credentials, or huge file dumps.**
- **Keep handoffs untracked by default.** In a git worktree, ensure `<project-root>/.gitignore` contains `handoff/` (append idempotently, accept equivalent rules such as `handoff` or `/handoff/`, create `.gitignore` if missing, never remove or rewrite existing lines). Do not `git rm` previously tracked handoff files. **Exception:** if the project's own instructions (`AGENTS.md`, `CLAUDE.md` or equivalent) explicitly say handoffs are exchanged through git (e.g., a two-machine workflow), follow the project instead: do not add the ignore rule, commit and push the new handoff per the project's commit rules, and leave older snapshots in place. If the project is not a git repository, skip the ignore step.
- **Follow the project's rules** for language and commits. Default: do not commit or push handoff files; with an explicit project exception, commit and push them as the project says.
- Keep it compressed: usually 1–3 pages, dense bullets, links to plans/memo instead of copying them.

## Procedure

1. Resolve the project root: `git rev-parse --show-toplevel`, or the workspace root if it is not a git repository.
2. Build the snapshot from the current conversation **and** the repo: task and acceptance, decisions, what is implemented and verified, current branch/dirty files, versions/tests/commands, what remains, risks, and the reading order. Prefer existing plan/audit files, memo facts, `git status`, and recent commits over guesswork. Read only what is needed.
3. Unless the project's instructions explicitly require git exchange, ensure `handoff/` is ignored: in a git worktree, check `.gitignore` (or `git check-ignore -q handoff/` after creating the directory); if missing, append this block idempotently:

   ```gitignore
   # Temporary timestamped handoff snapshots (read-only context, not records)
   handoff/
   ```

4. Create the unique path under `<root>/handoff/` and write exactly one file.
5. Use the template below, adapted to the project. Write in the project's working language (Russian for this user's projects); keep code identifiers and commands in English.
6. In chat, report the absolute path and a 3–6 bullet summary of what the handoff covers. Do not repeat the whole file. If the project requires tracked handoffs, commit and push the new file per the project's rules.

## Template

```markdown
# Handoff — <project> — <YYYY-MM-DD HH:MM>

**Status:** <one line: active / blocked / ready for review / done enough to continue>
**Task:** <what this work is about>
**Read first:** this file → <plan/audit links> → <memo facts>; if they disagree, memo wins.
**Working language:** <language>

## Goal and acceptance

- <goal>
- <how completion is judged>

## Decisions

- <decision, why, link to plan/audit or memo>
- <rejected alternatives that matter>

## Done and verified

- <implemented and tested; include test counts/commands>
- <what was explicitly not verified>

## Current state

- Branch / dirty files / uncommitted work
- Versions, ports, URLs, data directories
- Tests and builds: exact commands and results

## Remaining and next steps

1. <next concrete step>
2. <next concrete step>
3. <open decision or blocker>

## Entry points, commands, files

- `<path>` — <why it matters>
- `<command>` — <what it does>

## Risks and open questions

- <risk / unknown / assumption>

## Notes for the receiving agent

- This handoff is a read-only snapshot. Do not edit it.
- Durable facts and chronology go to the project memo as usual.
- If you need a new snapshot, create a new `handoff/handoff-YYYY-MM-DD-HHmmss.md`.
```

## Reading a handoff (receiving task)

When a task starts from a handoff:

1. Read the handoff, then the linked plans/audits and memo facts.
2. Check the current repo state (`git status`, recent commits, tests); the handoff is a snapshot in time and may be stale.
3. Do not modify the handoff and do not treat it as canonical. The project's `AGENTS.md` and memo are authoritative.
4. Record durable findings in memo; if the task needs to hand off again, use `/handoff` to create a fresh timestamped file.
