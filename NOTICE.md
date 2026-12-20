# Notice

## Licence
OpenSARAC is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License
as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version.
It is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See `LICENSE` for the full text.

Copyright (C) 2026 The OpenSARAC contributors.

## Original game and trademarks
"The SARAC Project" and "SARAC" are names of the original game and belong to their respective owners. OpenSARAC is an
independent reimplementation; it is not affiliated with, authorised or endorsed by them. The names are used only to
state compatibility.

This repository and the release packages contain **no files of the original game** – no executables, data containers,
models, textures, sounds, music, texts or dialogs. OpenSARAC reads these at run time from a copy the user owns. Do not
add original files to issues, pull requests or forks of this repository.

The screenshots in `docs/screenshots/` are pictures rendered by OpenSARAC from the original game's data; the artwork
they show belongs to the rights holders of the original game. They illustrate what the engine does and are not
covered by the licence of this repository.

The documentation describes file formats and game rules as far as they are needed for interoperability with the
original data; addresses such as `FUN_00410310` identify places in the original program for readers who want to compare
behaviour.

## Third-party software
Built from source or linked from the system, each under its own licence:
- SDL3 – zlib licence
- GameNetworkingSockets – BSD 3-clause licence (with its dependencies, e.g. OpenSSL/protobuf, under their licences)
- SQLite – public domain
- OpenSSL – Apache License 2.0; Protocol Buffers – BSD 3-clause licence; Abseil – Apache License 2.0
- Microsoft Visual C++ runtime (Windows packages only) – redistributable files of Visual Studio under Microsoft's terms
