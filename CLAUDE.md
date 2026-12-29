# Archer: notes for Claude

- Design and spike order: `docs/design.md`. Read it before any work here.
- The reference implementation of the lighting is the Christmas Carol repo, `C:\Users\Sean\Downloads\Christmas Carol` (`docs/lighting/README.md`, `docs/lighting/ideas.md`). Its toolchain (WSL SH-2 GCC + libyaul), `saturn/build.sh`, bench harness and web/itch page are meant to be reused here.
- Never commit the Saturn BIOS, BBC library audio (raw or processed), or raw PBR downloads. Files for the user, and anything large or licensed, go in git-ignored `private/` (not the scratchpad).
- fal.ai costs money: generate the minimum, do edits locally.
