# Natural Earth 1:110m land

`ne_110m_land.json` is Natural Earth's 1:110m physical vectors, land (version 5.1.2), in the small
form the library's globe draws (Madoverse.app, `src/madoverse/library_globe_macos.mm`): `rings` holds
one flat array of longitude and latitude pairs per ring, rounded to 0.01 degree, each ring closed
implicitly (the last point joins the first).

- Source: `https://raw.githubusercontent.com/nvkelso/natural-earth-vector/v5.1.2/geojson/ne_110m_land.geojson`
  (SHA-256 `9e0729ee253ca7d7a5c4ae9395fb1902264c5377c52e224d13dd85010e2835d9`, 138160 bytes), fetched once
  on 2026-10-26.
- Licence: public domain. Natural Earth's terms of use place all its raster and vector map data in the
  public domain (https://www.naturalearthdata.com/about/terms-of-use/); credit ("Made with Natural
  Earth") is optional.
- Made by `scripts/fetch-natural-earth-land.sh` (explicit, checked against the pinned hash and size,
  converted with `python3 -I`); the application never downloads it. Recorded in `docs/dependencies.md`.
