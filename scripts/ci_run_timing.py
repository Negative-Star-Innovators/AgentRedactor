#!/usr/bin/env python3
"""Run timing report for CI workflows.

Reads the current GitHub Actions run over the API and reports:
- queue time (created -> started) for the run
- per-step durations across all jobs (top 20 in the step summary)
- per-job totals (runner, conclusion, duration)

Writes a "### Step timing" / "### Job timing" section to GITHUB_STEP_SUMMARY
and CI_TIMING lines to the log. Stdlib only; runs in any workflow job that
has GITHUB_TOKEN with actions:read.
"""
import datetime
import json
import os
import urllib.request


def timestamp(value):
    return datetime.datetime.fromisoformat(value.replace("Z", "+00:00")) if value else None


def seconds_between(start, end):
    a, b = timestamp(start), timestamp(end)
    return round((b - a).total_seconds(), 1) if a and b else None


def fetch_json(url, token):
    request = urllib.request.Request(
        url,
        headers={
            "Accept": "application/vnd.github+json",
            "Authorization": f"Bearer {token}",
            "User-Agent": "agentredactor-ci-timing",
            "X-GitHub-Api-Version": "2022-11-28",
        },
    )
    with urllib.request.urlopen(request, timeout=15) as response:
        return json.load(response)


def jobs_for_run(repository, run_id, token):
    jobs = []
    page = 1
    while True:
        data = fetch_json(
            f"https://api.github.com/repos/{repository}/actions/runs/{run_id}/jobs"
            f"?per_page=100&page={page}",
            token,
        )
        batch = data.get("jobs", [])
        jobs.extend(batch)
        if len(jobs) >= data.get("total_count", len(jobs)) or not batch:
            return jobs
        page += 1


def cell(value):
    return str(value).replace("|", "\\|")


def main():
    repository = os.environ.get("GITHUB_REPOSITORY")
    run_id = os.environ.get("GITHUB_RUN_ID")
    token = os.environ.get("GITHUB_TOKEN")
    if not repository or not run_id or not token:
        print("CI_TIMING queue measurement unavailable (missing GitHub context)")
        return

    try:
        run = fetch_json(f"https://api.github.com/repos/{repository}/actions/runs/{run_id}", token)
    except Exception as error:
        print(f"CI_TIMING run fetch failed: {type(error).__name__}")
        return

    created = timestamp(run.get("created_at"))
    started = timestamp(run.get("run_started_at"))
    queue_seconds = max(0, round((started - created).total_seconds(), 3)) if created and started else None
    created_text = created.isoformat() if created else "unknown"
    started_text = started.isoformat() if started else "unknown"
    queue_text = str(queue_seconds) if queue_seconds is not None else "unknown"
    print(f"CI_TIMING createdAt={created_text} startedAt={started_text} queueSeconds={queue_text}")

    step_rows = []
    job_rows = []
    try:
        jobs = jobs_for_run(repository, run_id, token)
    except Exception as error:
        print(f"CI_TIMING jobs fetch failed: {type(error).__name__}")
        jobs = []

    for job in jobs:
        if job.get("name") == "timing":
            continue  # this reporting job itself
        job_name = job.get("name", "?")
        labels = ",".join(job.get("labels") or ["?"])
        job_secs = seconds_between(job.get("started_at"), job.get("completed_at"))
        job_rows.append((job_name, labels, job.get("conclusion", "?"), job_secs))
        for step in job.get("steps", []):
            secs = seconds_between(step.get("started_at"), step.get("completed_at"))
            if secs is not None:
                step_rows.append((secs, job_name, step.get("name", "?")))

    step_rows.sort(key=lambda row: row[0], reverse=True)
    for secs, job_name, step_name in step_rows[:10]:
        print(f"CI_TIMING slowest: {secs:>9}s  {job_name} :: {step_name}")

    lines = ["### Step timing", "", "| Step | Job | Duration (s) |", "| --- | --- | ---: |"]
    for secs, job_name, step_name in step_rows[:20]:
        lines.append(f"| {cell(step_name)} | {cell(job_name)} | {secs} |")
    lines += ["", "### Job timing", "", "| Job | Runner | Conclusion | Duration (s) |", "| --- | --- | --- | ---: |"]
    for job_name, labels, conclusion, job_secs in job_rows:
        duration = job_secs if job_secs is not None else "—"
        lines.append(f"| {cell(job_name)} | {cell(labels)} | {conclusion} | {duration} |")

    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf-8") as handle:
            handle.write("### Run timing\n\n")
            handle.write(f"- Created: `{created_text}`\n- Started: `{started_text}`\n- Queue: **{queue_text} seconds**\n\n")
            handle.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
