# rdocx-layout 0.17.0

Copyright © 2025 tensorbee. The local copy uses the MIT option in the
upstream manifest. The source files and README come from the published
[crate](https://crates.io/crates/rdocx-layout/0.17.0), SHA-256
`9d394d5a2cf86c10d446da5fdf1ed4a6490c03d6aa5c948067e57c4726293c77`.
The corresponding [upstream revision](https://github.com/tensorbee/rdocx/tree/eb980e94c8ae1f8b42612f918482bc627e0141a0/crates/rdocx-layout)
includes the original license in the repository root.

Rusty-office modifies three layout decisions. Each change has a Rusty-office
comment and a regression test in `src/render/tests.rs` in the project root.

- `table.rs` allows limited grid overhang for legacy top-level inline tables.
- `paginator.rs` retains spacing before the first paragraph on the first page.
- `engine.rs` resolves single-byte symbol bullets through the symbol font mapper.

The root Cargo manifest patches only rdocx-layout. Build and test from the
root. Some upstream tests in the published crate refer to resources kept
in the upstream monorepo. They are outside the root test suite.
