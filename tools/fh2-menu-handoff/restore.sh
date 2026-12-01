#!/usr/bin/env bash
set -euo pipefail
base=dd6df11e494edc53afc2014851d2049fad0a8d95
original=c12202c144481a0fa5fbc06fed82e77b2dac3630
root="$RUNNER_TEMP/fh2-menu-handoff"
mkdir -p "$root/payload" "$root/source"
cp -a tools/fh2-menu-handoff/. "$root/payload/"
gzip -dc "$root/payload/owned-fg-series.patch.gz" > "$root/source/owned-fg-series.patch"
echo '2aecbe58d63c72c15be04425a3638c4914f55fbbee5b14e8ad556f2d7794f81b  '"$root/source/owned-fg-series.patch" | sha256sum -c -
git config core.autocrlf false
git config user.name 'Azimuth CI'
git config user.email '41898282+github-actions[bot]@users.noreply.github.com'
git checkout --detach "$base"
test "$(git rev-parse HEAD)" = "$base"
git am --committer-date-is-author-date "$root/source/owned-fg-series.patch"
test "$(git rev-list --count "$base"..HEAD)" = 13
test "$(git rev-parse HEAD:bridge/streamline_live.cpp)" = c6536a360807bd3c47cf17ae132a7db029e79516
python - "$root" "$base" "$original" <<'PY'
import hashlib,json,pathlib,subprocess,sys
root,base,original=sys.argv[1:]
def git(*a):return subprocess.check_output(['git',*a],text=True).strip()
expected={'bridge/streamline_live.cpp':'c6536a3','bridge/streamline_owned_output.inl':'ad78b0e','bridge/streamline_transfer_probe.inl':'b438c99','src/present_trace.inl':'5c80c04','src/streamline_live.inl':'c010ece','bridge/streamline_physical_transfer.inl':'dc317b8','debug/Start-DebugCapture.ps1':'3b64e83','docs/FG_STREAMLINE_LIVE.md':'1066999','src/preview_capture.inl':'5f2fcb2','src/visible_sr.inl':'178af9f'}
ids={f:git('rev-parse','HEAD:'+f) for f in expected}
assert all(ids[f].startswith(v) for f,v in expected.items()),ids
changed=set(git('diff','--name-only',base,'HEAD').splitlines())
assert changed==set(expected),(changed,expected)
data={'public_base':base,'original_local_head':original,'reconstructed_head':git('rev-parse','HEAD'),'reconstructed_tree':git('rev-parse','HEAD^{tree}'),'original_sha_matches':git('rev-parse','HEAD')==original,'restored_commits':13,'patch_sha256':hashlib.sha256((pathlib.Path(root)/'source/owned-fg-series.patch').read_bytes()).hexdigest(),'restored_blobs':ids}
pathlib.Path('docs/FH2_OWNED_HANDOFF.json').write_text(json.dumps(data,indent=2)+'\n',encoding='utf-8')
print(json.dumps(data,indent=2))
PY
git log --format='%H %s' "$base"..HEAD > "$root/source/restored-history.txt"
cp "$root/payload/streamline_live.cpp" bridge/streamline_live.cpp
cp "$root/payload/streamline_menu_gate.h" bridge/streamline_menu_gate.h
cp "$root/payload/test_fg_menu_gate.cpp" tests/test_fg_menu_gate.cpp
cp "$root/payload/test_streamline_evidence.py" tests/test_streamline_evidence.py
cp "$root/payload/FG_OWNED_MENU_GATE.md" docs/FG_OWNED_MENU_GATE.md
cp "$root/payload/sr-build.yml" .github/workflows/sr-build.yml
test "$(git hash-object bridge/streamline_live.cpp)" = f8942485226b2d6a162bb878c24dbe96b92c86e8
test "$(git hash-object bridge/streamline_menu_gate.h)" = f4cd8dffb205dcc0c88bf79dead48fa5b79af964
python tests/test_streamline_evidence.py
mkdir -p "$root/checks"
c++ -std=c++17 -Wall -Wextra -Werror -O2 -Ibridge tests/test_fg_menu_gate.cpp -o "$root/checks/menu-gate"
"$root/checks/menu-gate" | tee "$root/source/host-gate-test.txt"
git add bridge/streamline_live.cpp bridge/streamline_menu_gate.h tests/test_fg_menu_gate.cpp tests/test_streamline_evidence.py docs/FG_OWNED_MENU_GATE.md docs/FH2_OWNED_HANDOFF.json .github/workflows/sr-build.yml
git diff --cached --check
git commit -m 'FH2: qualify fresh owned frames across menu and loading gaps'
git branch fh2-owned-menu-recovered HEAD
head="$(git rev-parse HEAD)"
git bundle create "$root/source/owned-menu-source.bundle" "$base"..refs/heads/fh2-owned-menu-recovered
git format-patch --stdout HEAD~1..HEAD > "$root/source/menu-continuity.patch"
git log --format='%H %s' "$base"..HEAD > "$root/source/complete-history.txt"
cp docs/FH2_OWNED_HANDOFF.json "$root/source/"
printf '%s\n' "$head" > "$root/source/commit.txt"
# Publish only to a new experiment branch; never force or touch PR #10.
# GitHub may reject a workflow-token update to a workflow file; the bundle
# still permits an exact Windows build and an explicit subsequent publication.
target=refs/heads/experiment/fh2-owned-menu-gate
existing="$(git ls-remote origin "$target" | cut -f1)"
if [ -z "$existing" ]; then
    if git push origin HEAD:"$target"; then echo PUBLISHED > "$root/source/publish-status.txt"
    else echo PUSH_REJECTED_SOURCE_BUNDLE_AVAILABLE > "$root/source/publish-status.txt"; fi
elif [ "$existing" = "$head" ]; then echo ALREADY_PUBLISHED > "$root/source/publish-status.txt"
else echo EXISTING_BRANCH_UNCHANGED > "$root/source/publish-status.txt"; fi
echo "recovered_head=$head" >> "$GITHUB_OUTPUT"
cat "$root/source/publish-status.txt"
