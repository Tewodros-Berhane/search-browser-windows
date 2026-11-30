# OpenCode jobs and model routing

Installed for Search with OpenCode 2.4.3 on 2026-11-30.

Start:
    cd C:/Users/Solomon/Desktop/Search/Search/search-browser-windows
    opencode

New sessions default to Explore with opencode/nemotron-3.5-lightning-free.
Use the commands below to select both the job and its model explicitly.
Switching only an agent through /agents does not necessarily change an existing
session's model. Ordinary messages continue using the current session model.

| Command | Agent | Model | Purpose |
| --- | --- | --- | --- |
| /find-code <question> | Explore | Nemotron 3.5 Lightning Free | File/symbol/test discovery, compact evidence |
| /trace-code <flow> | Tracer | GPT-6.1 Sol | Detailed read-only cross-file call/data trace |
| /design-change <change> | Shared planner | GPT-6.1 Sol | Scope, design, tasks, acceptance criteria |
| /implement-change <approved scope> | Build | GPT-6.1 Sol | Approved implementation |
| /review-change <focus> | Reviewer | GPT-6.1 Sol | Normal correctness/regression review |
| /deep-review <focus> | Reviewer | GPT-6.2 Sol | Explicit complex/security/architecture review |
| /verify-change <criteria> | Verifier | Nemotron 3.5 Lightning Free | Run approved checks and summarize evidence |
| /diagnose-change <failure> | Plan | GPT-6.1 Sol | Diagnose failures without source edits |

Example:
    /find-code trace omnibox navigation and locate its regression tests
    /design-change fix the reproduced navigation issue described above
Approve the plan, then:
    /implement-change implement only the approved navigation fix
    /review-change focus on navigation correctness and regressions
    /verify-change check the approved navigation acceptance criteria

The root opencode.jsonc is project configuration. The reusable copy is in the
starter kit's examples/opencode-v2/opencode.jsonc. There are no API keys, auth
plugins, new dependencies or live MCP integrations in this profile.

## Permissions and escalation

Explore and Reviewer cannot edit or execute shell commands. Their tool permissions
also prevent delegation; they cannot silently send work to a stronger agent.
Verifier cannot use direct editing tools and asks before shell commands. Approved
tests/builds may write outputs: this is an approval boundary, not an OS sandbox.
Build and Plan retain their native behavior; shell and external-directory access
require approval. Existing project instructions govern destructive commands,
dependency changes, migrations, production operations and Git mutations.
Do not use --auto when you want ask rules to remain approval gates.

Mechanical lookups delegated by Plan/Build should use Explore's free model.
A failed search or failed test should return evidence and recommend escalation.
Do not assume a stronger model was invoked simply because a prompt says so.
Use /diagnose-change or /deep-review explicitly.

## Reviews and diff handling

/review-change and /deep-review insert a fixed read-only Git diff against HEAD,
with external diff helpers/text conversion disabled. This includes staged and
unstaged tracked changes, not untracked files. Mention requested untracked files
explicitly so Reviewer can inspect them with read tools.
The fixed Git command runs during command expansion before the agent starts.
No user arguments are interpolated into shell commands. Reviewer itself has no
shell permission. Large dirty diffs increase context/usage; focus the review prompt
and use separate reviewed worktrees for unrelated tasks.

## Cost and model availability

The chosen free model passed a narrow read-only discovery smoke test on excerpts
of two Search headers and the five CTest registrations. That is not a broad
C++ reasoning benchmark or a guarantee of future availability.
GPT-6.1/6.2 Sol IDs were confirmed in this project's available catalog. Stronger
routes were configuration-validated; no paid/ChatGPT-model inference call was
needed for installation. They use the already connected OpenAI account.
Free model data handling follows its provider's terms, not the connected ChatGPT
account. Include only appropriate project context in requests.

If a model disappears or fails, report it rather than silently choosing another.
Inspect opencode models, then deliberately update the model fields in the relevant
agents and commands. Existing sessions retain model selections; use the job
commands or start /new after reloading configuration.

## Validation

Native debug agents resolved all five job agents and their model IDs.
The actual TUI showed /find-code autocomplete and expanded the command with its
argument; the session displayed Explore / Nemotron 3.5 Lightning Free.
The generic command.list API lists native server commands and is not evidence
that client-side custom slash commands are missing.

No source files, tests, architecture documents, active plans, dependency files or
Git history were changed by installing this profile. Existing dirty work remains.

Sources:
https://opencode.ai/docs/agents/
https://opencode.ai/docs/commands/
https://opencode.ai/docs/permissions/


## Exploration follow-up
The initial 12-step cap was too small for a full cross-file trace; Explore now has 24 steps. A realistic free-model retest completed more of the flow but still misinterpreted Boolean arguments and echoed historical test status. Keep /find-code for exact file/symbol/call-site discovery. Use /trace-code for detailed execution flow and condition interpretation with GPT-6.1 Sol. No explorer or tracer is allowed to run tests; test names are located, not verified. Old verification reports and process IDs are not current facts.
 A live GPT-6.1 Sol tracer recheck completed the requested flow in 10 model steps using only read/grep/glob, correctly mapping submit flags and stating tests were NOT RUN. The free-model retest took 19 steps and remained semantically unreliable for this task; increasing its cap alone was insufficient.


## OpenCode shared-record planner

`/design-change` uses the custom **planner** agent with GPT-6.1 Sol.
It reads the shared context and existing plans, and may edit Markdown only under
`docs/ai-collaboration/changes/` (including its registry). Application source,
dependencies, configuration, historical plans and shell commands are denied.
Read access to this workspace's docs, Mac reference and shared skills is explicitly
scoped; other external locations still require approval.

OpenCode's native **Plan** agent remains unchanged: it can discuss plans and use
its private plan directory, but it cannot save these shared records. Choose
`/design-change` for the durable OpenCode-to-Antigravity handoff.

Drafts must remain **Pending Owner Approval** until the owner approves them.
Do not create a parallel plan for existing G1-G4 work. Keep unresolved decisions
scoped to the proposed change; unrelated packaging/sync questions need not block
an independent feature plan.

The shared planner passed a live write smoke test in a disposable sibling-docs
workspace. No real feature plan, source implementation or application verification
was performed by that test.
