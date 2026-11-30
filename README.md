# Proto (working title)

A game for the NumWorks N0120 calculator, built as an external app (`.nwa`)
in C with EADK, with an SDL2 desktop build of the same code.

```sh
make device    # build/device/app.nwa: upload at https://my.numworks.com/apps
make desktop   # build/desktop/game: play on PC
make test
```

Needs `arm-none-eabi-gcc`, Node.js (for `nwlink`), a host `gcc`, and SDL2
(fetched automatically on Windows; `libsdl2-dev` / `brew install sdl2`
elsewhere). See `CLAUDE.md` for the architecture and project rules.

Started from NumWorks' [epsilon-sample-app-c](https://github.com/numworks/epsilon-sample-app-c)
(BSD licence, see `LICENSE`). NumWorks is a registered trademark.
