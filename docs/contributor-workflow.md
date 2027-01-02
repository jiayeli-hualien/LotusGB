# Contributor workflow

Use this guide when reviewing changes, deciding merge readiness, or managing issue labels. The general development rules are in [AGENTS.md](../AGENTS.md).

## Code review

These guidelines apply to AI-assisted development and review. Human contributors may use them as a reference.

### Priorities and severity

- Identify essential outcomes and behavior to preserve. Balance correctness, hardware accuracy, compatibility, player experience, and development effort.
- Assess impact and likelihood separately from confidence. Support findings with direct evidence or, when that is unavailable, verifiable indirect evidence and a convincing causal explanation linking a concrete trigger to the impact. Investigate credible severe risks even when rare. Speculation alone merits neither a finding nor a merge block.
- **P0 Critical** — Save corruption, data loss, or severe systemic failure. Block merge and address immediately.
- **P1 Major** — Unmet essential requirements, significant functional errors, or major compatibility regressions. Block merge.
- **P2 Minor** (limited impact) and **P3 Suggestion** (optional improvement) are non-blocking. Weigh the benefit against implementation, maintenance, and opportunity costs.

### Verification and scope

- Prefer regression tests that fail before the fix and pass afterward. A test that passes without the fix cannot demonstrate that fix. Require strong empirical evidence for high-risk changes.
- For low-risk fixes, accept a verifiable explanation when effective testing costs disproportionately more than the risk warrants. Specific test requirements in [AGENTS.md](../AGENTS.md) still apply.
- If scope or cost grows substantially, reassess what is essential, what to defer, and what to drop. Consider a different approach, narrowing scope, or reverting risky changes. Record unresolved nonessential work for follow-up.
- Focus merge decisions on problems introduced, worsened, or directly relied on by the change. Raise urgent pre-existing problems immediately. Record worthwhile unrelated improvements separately.

### Follow-up and completion

- Label unverified hypotheses clearly. State the basis, the predicted outcome, what observation would refute it, and why investigation is worthwhile.
- Established engineering practices can support non-blocking suggestions. Explain their relevance, benefits, and trade-offs. Convention alone does not establish a defect.
- Exercise independent judgment. Change conclusions when evidence or requirements change. A review may have zero findings.
- Verify earlier fixes and inspect new changes and their effects. Expand review when new evidence calls earlier conclusions into question. Raise missed major problems promptly and record missed minor ones separately.
- Recommend merging once essential outcomes are met, no blockers remain, verification matches the risk, and remaining concerns are accepted or deferred. Stop unless there is a concrete reason for another pass.

## Issue labels

Each issue carries exactly one label from each of three dimensions. Keep
each dimension to at most five labels; adding a new label needs maintainer
agreement.

- Priority: `P1`, `P2`, `P3`.
  - `P1` blocks players or the supported scope, including a policy decision
    and its implementation.
  - `P2` is meaningful player-facing friction or a known limitation.
  - `P3` is cleanup, maintenance, observation or minor player-facing
    issues with negligible impact; it blocks nobody.
- Module: `gb`, `gba`, `link-policy`, `build`, `shared`.
- Type: `decision`, `feature`, `known-limitation`, `bug`, `maintenance`.
