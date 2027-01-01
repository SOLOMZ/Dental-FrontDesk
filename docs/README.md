# FrontDesk: the documentation

| you want to | read |
|---|---|
| install it, start it the first time, move it to another computer | [install.md](install.md) |
| work with it: every tab, key, list, form and setting | [user-guide.md](user-guide.md) |
| copies of the clinic: daily, on a second disk, packed; getting one back | [backup.md](backup.md) |
| let the agent do the work | [llm-chat.md](llm-chat.md) |
| choose the model for the agent and for speech, lend them to other computers | [models.md](models.md) |
| have X-rays looked at | [unified-client.md](unified-client.md) |
| know what is protected, and what is not | [security.md](security.md) |
| find out why something does not work | [troubleshooting.md](troubleshooting.md) |
| look up an option, a variable, a file, a table | [reference.md](reference.md) |

**For the desk's own rules**: [the morning list of problems](morning-exception-queue.md), step by step;
[what to do when something goes wrong](escalation-matrix.md); [how FrontDesk and the practice software
share the work](pms-integration-layers.md).

**For those who change the program**: [how it fits together](architecture.md);
[building, testing, packing](development.md); [`AGENTS.md`](../AGENTS.md), which file to open for
which change; [speed and memory, measured](performance.md).

**Before real patients**: [is it ready?](production-readiness.md); [what the security reviews
found](security-audit-2026-12.md); [encryption that lasts against quantum computers](pqc-playbook.md).

One thing is explained in one place, the others link to it. `tools/check_map.py`, part of `make test`,
checks that every link leads somewhere and that every option and variable of the programs is in
[reference.md](reference.md).
