#!/usr/bin/env python3
import datetime
import json
import os
import urllib.request


def timestamp(value):
    return datetime.datetime.fromisoformat(value.replace("Z", "+00:00")) if value else None


def main():
    repository = os.environ.get("GITHUB_REPOSITORY")
    run_id = os.environ.get("GITHUB_RUN_ID")
    token = os.environ.get("GITHUB_TOKEN")
    if not repository or not run_id or not token:
        print("CI_TIMING queue measurement unavailable (missing GitHub context)")
        return
    request = urllib.request.Request(
        f"https://api.github.com/repos/{repository}/actions/runs/{run_id}",
        headers={
            "Accept": "application/vnd.github+json",
            "Authorization": f"Bearer {token}",
            "User-Agent": "agentredactor-ci-timing",
            "X-GitHub-Api-Version": "2022-11-28",
        },
    )
    try:
        with urllib.request.urlopen(request, timeout=15) as response:
            run = json.load(response)
    except Exception as error:
        print(f"CI_TIMING queue measurement failed: {type(error).__name__}")
        return
    created = timestamp(run.get("created_at"))
    started = timestamp(run.get("run_started_at"))
    queue_seconds = max(0, round((started - created).total_seconds(), 3)) if created and started else None
    created_text = created.isoformat() if created else "unknown"
    started_text = started.isoformat() if started else "unknown"
    queue_text = str(queue_seconds) if queue_seconds is not None else "unknown"
    print(f"CI_TIMING createdAt={created_text} startedAt={started_text} queueSeconds={queue_text}")
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf-8") as handle:
            handle.write(f"### Run timing\n\n- Created: `{created_text}`\n- Started: `{started_text}`\n- Queue: **{queue_text} seconds**\n")


if __name__ == "__main__":
    main()
