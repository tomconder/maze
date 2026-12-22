---
name: pull-requests
description: "Use when writing or editing a pull request title or body, or when merging a pull request."
---

# Pull Requests

* Don't write essays. Write a concise body.
* Use bullet points, code snippets, and Mermaid diagrams.
* For visual changes, show a before/after table with images.
* For benchmarks, show before/after tables (baseline from target branch).
* Merge with a merge commit. Every commit stays in history, so write each commit message to stand alone.
* For large or high-risk changes, write it like a technical blog post.
* Set the body with `gh pr create/edit --body-file <file>`. `--body -` does not read stdin; it sets the body to a literal `-`. Read the body back with `gh pr view <n> --json body -q .body`.
* Follow `.github/PULL_REQUEST_TEMPLATE.md`. Check the global invariants in the `architecture` skill.
* Under Testing, give evidence, not "tests pass": for example, `--capture-frames 120` captures byte-identical to main, or a `capture_timing.txt` table. Name the paths, platforms or passes you did not exercise, and known limits.
* Say "No behavior change." for a refactor.
