# LibreGPU Agent & Contributor Instructions

## Prose Style
Apply ASD-STE100 Simplified Technical English to all prose (docs, comments, commit messages, PR text):
- One idea per sentence. Max 20 words.
- Active voice. Present tense where true.
- Instructions in imperative: "Run X", not "X should be run".
- One term per concept. No synonym rotation.
- Noun clusters max 3 words.
- Cut fillers. Keep every word that removes ambiguity.

## Clean-Room Rules
- Follow [`CHARTER.md`](CHARTER.md) for all hardware-specific firmware backends.
- Never copy proprietary vendor code, disassembly, or headers into this repository.
- Keep `include/libregpu/` 100% vendor-neutral and dual-licensed (`GPL-2.0-only OR MIT`).
- Keep `linux/` core DRM code 100% vendor-neutral; isolate hardware boot/doorbell shims in `linux/transport/`.
- Build firmware with `-Wall -Wextra -Werror` and zero `libgcc` dependencies.
