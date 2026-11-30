---
name: review-change
description: Reviews a focused diff for concrete correctness and regression risks.
---

# review change

Read the requirements and relevant invariants, then inspect the diff and callers. Prioritize behavior, error handling, data compatibility, concurrency and missing meaningful verification. Report actionable findings with severity, path/line, failure scenario and suggested correction. Separate blocking findings from questions. Do not edit during review unless asked. State exactly what was inspected and which checks were not run. Another model's identity or independence must not be fabricated.
