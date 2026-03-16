---
name: asyn-log-anomaly-summary
description: Add and maintain AI-assisted log anomaly summarization for the asyn-log-system-cloud-storage repository. Use when extending the async logger, scanning rolled log files, clustering repeated ERROR/FATAL or burst WARN events, generating LLM summaries from log evidence, exposing recent anomaly summary APIs, or preparing interview-ready AI observability demos around the existing C++ logging pipeline.
---

# Async Log Anomaly Summary

## Overview

Add a fast, interview-friendly anomaly summary layer on top of the existing async logging system. Prefer deterministic detection plus LLM summarization over model training or synchronous inference inside the C++ request path.

## Working Principles

Apply these rules before designing or coding:
- Prefer the smallest change set that can produce a believable, runnable demo.
- Prefer sidecar, batch, or read-only integration points over deep changes to the C++ hot path.
- Align on ambiguous requirements before editing code. If the user does not clearly specify integration mode, output format, or where the result should be visible, ask concise clarification questions first.
- Prioritize architectural fit over feature count. A smaller but cleaner integration is better than a larger, fragile implementation.
- Avoid speculative edge-case handling and heavy defensive coding for the MVP. Add only the checks needed to keep the main flow runnable and understandable.
- Optimize for smooth execution of the happy path first. Only harden later if the user explicitly asks.

## Start From The Existing Pipeline

Read these files first:
- `src/server/Test.cpp`: logger initialization and server startup
- `log_system/logs_code/AsyncLogger.hpp`: async log formatting, enqueue, and `ERROR`/`FATAL` backup trigger
- `log_system/logs_code/Message.hpp`: runtime log line format
- `log_system/logs_code/LogFlush.hpp`: rolled file sink under `./logfile/`
- `src/server/Service.hpp`: place for read-only HTTP endpoints if summaries must be served by C++

Current flow:
`business code -> AsyncLogger -> AsyncWorker -> LogFlush -> logfile/*.log`

Treat the log writer as stable infrastructure. Add the anomaly summarizer beside it, not inside it.

## Prefer This Architecture

Use this default design for MVP:
1. Keep C++ logging unchanged.
2. Scan rolled log files from `./logfile/` with a sidecar or batch job.
3. Parse lines into structured records: timestamp, level, logger, file, line, payload.
4. Normalize payloads into signatures by removing volatile values.
5. Group by signature within a time window.
6. Mark anomaly candidates with deterministic rules.
7. Ask an LLM to summarize each anomaly group.
8. Persist summaries to JSON or SQLite.
9. Expose read-only recent summaries through a new endpoint or CLI output.

Prefer Python for the summarizer. It is faster to ship and easier to integrate with an LLM SDK than extending the C++ service for every experiment.

## Keep Scope Tight

For an interview-oriented demo, answer only these questions:
- What abnormal events happened recently?
- How many times did each event occur?
- Which file and line produced them most often?
- What is the likely cause?
- What should an operator check next?

Do not build:
- model training
- realtime streaming alerting
- distributed log pipelines
- vector databases
- deep changes to request handling

When choosing between two implementations, prefer the one that:
- touches fewer existing C++ files
- introduces fewer new runtime dependencies
- keeps the log producer path unchanged
- is easier to explain on a whiteboard in 2 minutes

## Detect Anomalies With Rules First

Use simple rules that are easy to explain:
- Treat all `ERROR` and `FATAL` lines as anomaly candidates.
- Treat `WARN` as anomalous only when the same normalized signature bursts over a threshold in a short window.
- Add explicit rules for startup failures, config parse failures, bind failures, file open failures, decompress failures, and backup failures.
- Ignore isolated `INFO` and `DEBUG` unless they help reconstruct context for a nearby anomaly.

Use grouped evidence instead of raw single lines. The LLM should summarize a cluster, not every log line.

## Parse Logs Defensively

`log_system/logs_code/Message.hpp` formats logs roughly as:
`[HH:MM:SS][thread_id[LEVEL][logger][file:line]\tpayload`

Example rolled logs in `src/server/logfile/` show the thread-id bracket is not perfectly balanced. Do not overfit to one regex. Prefer a tolerant parser that:
- extracts `LEVEL`, `logger`, `file:line`, and payload if possible
- falls back to storing the raw line if parsing is partial
- never drops a line silently

## Use This Summary Schema

Store one record per anomaly cluster with these fields:
- `summary_id`
- `time_window_start`
- `time_window_end`
- `level`
- `signature`
- `occurrences`
- `top_source`
- `sample_logs`
- `ai_title`
- `ai_summary`
- `likely_root_cause`
- `impact`
- `next_checks`
- `status`

Keep the schema stable. It is easier to build an API, a page, and an interview story around fixed fields.

## Add Features In This Order

1. Build a parser for rolled log files.
2. Build signature normalization and time-window grouping.
3. Implement deterministic anomaly rules.
4. Persist grouped anomalies to JSON.
5. Add LLM summarization for each group.
6. Add a read-only endpoint such as `GET /log/summary/recent`.
7. Add a simple UI card only if time remains.

If time is extremely tight, stop after step 5 and expose results from a generated `anomaly_summary.json`.

## Integrate With The Repo Safely

Prefer these boundaries:
- Summarizer job: separate script or sidecar process
- Summary persistence: new file such as `src/server/anomaly_summary.json` or a dedicated runtime directory
- HTTP serving: add one read-only route in `src/server/Service.hpp`
- Frontend: extend `src/server/index.html` only after the backend is stable

Avoid these boundaries:
- calling an LLM from `AsyncLogger::serialize()`
- blocking inside `AsyncWorker`
- changing `RollFileFlush` to perform summarization
- coupling anomaly summaries to `DataManager`, which manages file storage metadata, not logs

Apply a minimal-intrusion preference order:
1. Standalone script that reads rolled logs and writes summary JSON
2. Standalone script plus one read-only C++ endpoint
3. Script plus lightweight UI section
4. Only if explicitly required, deeper integration into the C++ service

Do not start with option 4.

## Clarify Before Coding When Needed

Stop and ask targeted questions if any of these are unclear:
- Should the demo be file-only, API-based, or visible in the existing page?
- Should summaries be generated on demand or by batch refresh?
- Should the persisted result be JSON or SQLite?
- Is adding a small Python dependency acceptable?

Prefer 1 to 3 concrete questions. Ask only what changes architecture or integration scope.

## Use This Endpoint Contract

If exposing summaries from the C++ service, use a small contract:
- `GET /log/summary/recent`
  Return recent anomaly summaries as JSON.
- `GET /log/summary/recent?status=open`
  Filter by status if needed.
- `POST /log/summary/refresh`
  Add only if the refresh is local and cheap. Prefer not to implement this for MVP.

Keep serving logic separate from summary generation. The C++ server should read prepared summary data instead of generating it on request.

If the user does not need an HTTP interface, skip this section in implementation and keep the result file-based.

## Prompt The LLM With Evidence, Not With The Whole File

Send only:
- cluster metadata
- the top repeated lines
- first and last occurrence
- source file and line frequencies
- concise repo context: `C++ libevent file service with async logger and rolled file sink`

Ask for strict JSON output. Reject free-form prose.

Recommended LLM output:
```json
{
  "ai_title": "string",
  "ai_summary": "string",
  "likely_root_cause": "string",
  "impact": "string",
  "next_checks": ["string"],
  "confidence": "high|medium|low"
}
```

## Validate With Local Evidence

Before claiming the feature works:
- parse at least one existing rolled log file from `src/server/logfile/`
- verify that repeated lines collapse into one signature
- verify that sample logs are preserved
- verify that a no-error window produces no anomaly summary
- verify that the API or output file remains readable when parsing fails partially

Do not spend MVP time on exhaustive boundary validation. Validate the intended demo path end to end first.

## Use This Interview Framing

Describe the feature like this:
`I added an AI-assisted observability layer on top of the existing asynchronous logging pipeline. I used deterministic rules for anomaly recall and LLM summarization for operator-friendly diagnosis, so the system stays explainable, cheap, and easy to demo.`

Be ready to explain these tradeoffs:
- Why not put LLM calls in the hot path: latency and stability risk
- Why rule-based detection first: reliable recall under time constraints
- Why summaries are offline or nearline: simpler system boundary
- Why keep fixed JSON fields: easier API and UI integration
- Why minimal code intrusion matters: lower regression risk in an existing C++ project

## Watch For Repo-Specific Pitfalls

Account for these issues while implementing:
- `AsyncLogger.hpp` already blocks on backup work for `ERROR` and `FATAL` via `tp->enqueue(...).get()`. Do not add more synchronous work there.
- `LogFlush.hpp` writes rolled files under `./logfile/` relative to the server working directory.
- `Service.hpp` already mixes UI and API logic; keep added routes small and read-only.
- Some project code and config parsing are fragile. Do not let anomaly summarization depend on perfect parsing of every upstream component.

## Finish Condition

Consider the MVP complete when:
- a new error cluster can be detected from rolled logs
- the cluster can be summarized into stable JSON
- the summary can be viewed from a file or a read-only endpoint
- the design can be explained in 2 minutes without handwaving

Do not expand beyond MVP until these are true on the happy path.
