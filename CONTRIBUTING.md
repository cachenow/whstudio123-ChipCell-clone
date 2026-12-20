# Contributing to ChipCell

**English** · [简体中文](CONTRIBUTING.zh-CN.md) · [ChipCell home](README.md)

Start with the [receive-only build](docs/getting-started.md). You can check compilation, capture timing and calibration without a test SIM. Hardware transmission is optional and requires an authorized, RF-isolated setup.

Choose a reproducible experiment from the [roadmap](ROADMAP.md). Check the [settings guide](docs/settings.md) before changing a parameter.

## Report a result

Include the ChipCell commit, ESP-IDF revision, board and memory configuration, oscillator, enabled ChipCell options and the expected and observed behavior. State whether you used a host test, a TX-off rehearsal or a real phone. For example, a useful HTTP report lists the number of complete responses, attempts, timeouts, test duration and bearer restorations.

Share only the relevant redacted counters. Remove serial numbers, MAC addresses, subscriber identifiers and device addresses from logs. Never post keys, SIM profiles, NVS images, flash backups, captures or unfiltered terminal output. Use a private channel for sensitive findings.

## Submit a change

- Keep patches focused. Put host experiments, generated builds and personal settings outside the firmware tree.
- Include timing evidence for changes to the RF path. Report playback gaps, late feedback and missed captures separately from CRC failures. Compare runs with the same build options and traffic.
- For changes to fixed tables, document the generator revision, cell parameters, table provenance and how the output was verified. Keep the default build TX-off.
- Update both language editions together. Keep English in the unqualified Markdown file and use `.zh-CN.md` for Simplified Chinese. Link each pair at the top of both pages.

## Before sharing a source snapshot

Run `git diff --check`, inspect tracked files and build from a fresh export. Include only intended changes in the commit. From the repository root, export a clean source archive with the commands below.

```sh
git status --short
git ls-files
git archive --format=zip --prefix=chipcell/ -o ../chipcell-source.zip HEAD
```

The archive includes committed files and omits Git history. Review the archive separately. Git ignore rules do not protect files that were already committed. A push also publishes reachable history and author metadata.
