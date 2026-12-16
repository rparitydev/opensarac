## What and why
<!-- What does this change, and why? Link the issue if there is one. -->

## Checklist
- [ ] No original game files are added (`python3 -I tools/check_public.py src tests config CMakeLists.txt docs` passes)
- [ ] Builds and the tests pass (`ctest -L nodata`; with game data: the full `ctest`)
- [ ] Behaviour follows the original, or the deviation is listed in `docs/deviations.md` and marked in the code
- [ ] Server: every new state-changing message is checked on the server and covered by a forged-message test
- [ ] Server: new state is stored in the database and survives a restart (self test)
- [ ] Documentation updated (`docs/gameplay/`, `docs/formats/`, `docs/protocol.md`, `docs/server.md`, `CHANGELOG.md`)
