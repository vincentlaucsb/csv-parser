# Internal architecture documentation

Follow the repository AGENTS.md, including the protected DFA rules.
For changes to execution paths, dispatch, ownership, concurrency or parser
architecture, update the relevant [architecture diagrams and coverage
matrix](../../docs/architecture/paths.md) and the local architecture index
in the same change. Documentation is part of the definition of done.

Keep Mermaid diagrams for API dispatch, scanning and classification,
materialization and ownership, speculative scheduling, native binding,
callback delivery and optimization coverage. Link nodes to source where
practical. Verify each edge against actual template instantiations,
compile-time options, runtime selection and fallbacks. Label shipped,
beta, experimental and proposed behavior separately. Source presence
alone is insufficient evidence of an active path.

For architecture-changing pull requests, compare the current master
branch with the full PR head in the description's before and after
diagrams. Label both revisions and verify them against the source.
Refresh the comparison when either side changes. Keep intermediate
commits and experimental baselines in the benchmark notes.

Mark added, removed and bypassed stages and identify affected public
APIs. Explain eligibility and fallback conditions, changes
to allocation, copies, lifetime, synchronization and thread affinity.
Update the workflow matrix. Compare PR performance against master as
well. For a new API, name the equivalent workload on master and include a
same-API control when available. In experiment notes identify which stages
change and which remain fixed, with evidence of execution and limitations.
