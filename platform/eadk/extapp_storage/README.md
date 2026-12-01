# NumWorks Extapp Storage (vendored)

`storage.c` and `storage.h`, unmodified, from
https://framagit.org/Yaya.Cout/numworks-extapp-storage at commit
`47cef1110f04c5f909cf814b39ee2c93565f8893` (fetched 2026-12-01). Licence:
BSD or MIT at our choice (`LICENSE`, `LICENSE-MIT`). Documented at
https://nwagyu.org/reference/apps/storage.html ("Accessing storage").

It reads and writes Epsilon's file storage (the records Python scripts live
in) directly in RAM, finding it through the userland header at fixed
addresses. Things to know (from reading the source):

- `extapp_fileWrite` always appends: it doesn't replace a record of the
  same name. `platform/eadk/save_store.c` erases first.
- Only the storage magic is checked on the N0120; `save_store.c` also
  checks the userland header's magic before trusting the addresses.
- It writes Epsilon's RAM buffer, so a record lasts as long as Epsilon's
  storage does (it isn't written to flash).

Built with `-fgnu89-inline` (its `inline uint32_t reverse32` has no
external definition under C99 rules).
