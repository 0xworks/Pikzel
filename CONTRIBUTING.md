# Contributing

Pikzel is a one-person project. **The most useful way to help is to report bugs clearly.**

## Reporting bugs

Please [search the existing issues](https://github.com/0xworks/Pikzel/issues?q=is%3Aissue) and the [known limitations](docs/Limitations.md) first, then [open an issue](https://github.com/0xworks/Pikzel/issues/new) with:

- **What happened, and what you expected instead.**
- **Steps to reproduce it**, starting from a new project or one of the programs in `examples/` if you can. A bug that can be reproduced is far more likely to be fixed.
- **The commit** you built (`git rev-parse HEAD`), and the CMake preset.
- **Your system:** operating system, GPU and driver version, and whether you used Vulkan or D3D12.
- **The log output or error message**, as text. A packaged game writes a log file (see [No console, and the log](docs/Player.md#no-console-and-the-log)).
- **A screenshot or short video**, if the problem is something you can see.

For a build failure, include the compiler and CMake versions and the first error in the output. For a crash, a call stack from a debug build helps a great deal.

Please put one bug in each issue. Reports are read, but there is no promise of when, or whether, a bug will be fixed.

If a problem could put people who run Pikzel at risk, such as a file that can run code when it is opened, please don't post the details in a public issue. Open one that only asks for a private way to send them.

## Pull requests

**Please don't expect a pull request to be accepted.** Reviewing code properly takes time that a solo project rarely has, and whatever is merged has to be maintained afterwards. Most pull requests will be closed without a detailed review, however good they are. That is about time, not the quality of your work.

Something truly exceptional might be an exception. If you think you have it, open an issue describing the idea **before** you write the code, so that you don't spend your time on something that won't be merged.

If you have found the cause of a bug, describe it in the issue. An explanation, or a few lines showing the fix, is often as useful as a pull request.

## Ideas and feature requests

The [roadmap](docs/DesignGoals.md#project-status) shows what is planned. Suggestions are welcome as issues, but most won't be taken up.

## Making your own version

Pikzel is under the [MIT License](LICENSE.md), so you are free to fork it, change it, and use it in your own projects, commercial ones included. You don't need permission, or for a change to be accepted here. The [docs](docs/) explain how each part works and why it was built that way.
