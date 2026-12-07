Wslay 1.1.1, upstream tag `release-1.1.1`, commit
`c9a84aa6df8512584c77c8cd15be9536b89c35aa`.
Source: https://github.com/tatsuhiro-t/wslay

The library C sources and headers and MIT license are copied from the tag.
The public header adds an MSVC `ssize_t` typedef, guarded consistently with
libuv. The CMake wrapper configures the upstream headers and builds a static
`oi_wslay` target.
