# Contributing

Thanks for helping improve xixi-gadget. The project is in developer preview and welcomes reproducible bug reports, documentation fixes and focused changes.

## Before making a change

- For firmware, audio, protocol or agent-flow changes, open an issue first so the intended behavior can be discussed.
- Keep the connected Waveshare board as a reference profile; preserve support for user-defined hardware.
- Keep voice turns push-to-talk initiated and the Hub connected to exactly one configured local agent.
- Keep the Hub control API loopback-only by default. Do not add background polling or automatic approval of agent side effects.
- Do not commit credentials, device keys, personal endpoints, private logs or customer data. Use clearly fake values in examples.

## Pull requests

- Keep each PR focused and describe the user-visible behavior.
- Include the board profile and host OS you used, the commands or steps you ran, and the result. If you could not run a check, say so.
- Call out protocol, storage, partition or setup changes and any migration steps.
- Update the relevant docs and changelog entry for user-visible changes.
- Keep firmware changes reviewable; flashing or changing device state is not part of routine review.

By contributing, you agree that your contribution is provided under the repository's Apache-2.0 license.
