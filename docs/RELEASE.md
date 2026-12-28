# Release Checklist (`sk3` + `skred-web`)

1. **Bump `sk3` version**:
   - Update `VERSION` (`X.Y.Z`) and commit to `main`.
   - Run `make test`.
2. **Tag and publish `sk3` release**:
   - `git tag vX.Y.Z && git push origin main vX.Y.Z`
   - Wait for `.github/workflows/release.yml` (`Release Distributions`) to succeed and publish `skred-X.Y.Z-maxed-wasm.zip` + native/installer artifacts.
3. **Sync `skred-web` to `X.Y.Z`**:
   - In `octetta/skred-web`, update `WASM_VERSION.txt` to `X.Y.Z` (if `DISPATCH_TOKEN` is configured, `release.yml` dispatches `skred-web` automatically; `WASM_VERSION.txt` should still match `X.Y.Z` so local `./fetch-wasm.sh` and subsequent deploys stay pinned).
   - Push `skred-web` `main` and verify `.github/workflows/deploy.yml` passes its browser smoke check and deploys to GitHub Pages.

## Optional: Automatic Cross-Repo Dispatch (`DISPATCH_TOKEN`)
To have `vX.Y.Z` release tags on `octetta/sk3` automatically trigger `octetta/skred-web` deploys:
1. Create a fine-grained GitHub PAT scoped to `octetta/skred-web` with **Contents: Read** and **Actions: Read & Write** (or classic PAT with `repo` scope).
2. Add it as a repository secret on `octetta/sk3`:
   ```bash
   gh secret set DISPATCH_TOKEN -R octetta/sk3
   ```
