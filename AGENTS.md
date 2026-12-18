## Thermavip knowledge management

At the beginning of a development session:

- Read the opening section of
  docs/thermavip/Thermavip-Handoff.md.
- Read docs/thermavip/SESSION.md.
- Load only the documentation relevant to the current task.
- Verify the current source revision and local modifications.
- Preserve existing optimizations and local configuration.

During development:

- Record significant architectural decisions.
- Record confirmed bugs and their solutions.
- Preserve benchmark results and unsuccessful experiments.
- Distinguish tested implementations from proposed changes.
- Prefer minimal source modifications.

At meaningful development checkpoints:

- Update SESSION.md with the current development state.
- Integrate durable knowledge into the relevant documentation.
- Remove obsolete information.
- Record unresolved issues and the next development steps.
- Update relevant entries in documentation files.

Always:

- When updating markdown files, always use relative links to reference other repository files.

## Knowledge precedence

- Current source code is authoritative for implementation details.
- SESSION.md describes the latest development state.
- Architecture documents describe the intended design.
- DesignDecisions.md preserves the rationale behind existing choices.
- PerformanceBenchmarks.md contains historical measurements.
- Verify documentation against source code when inconsistencies arise.
- Update documentation whenever implementation changes invalidate it.