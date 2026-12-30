#!/usr/bin/env bash
# Publishes the Quest build to the Meta Horizon Store with Meta's own command line utility (ovr-platform-util).
#
#   meta-publish.sh upload  <file.apk> <release-name>        upload the APK to a release channel (default: alpha)
#   meta-publish.sh promote <source-channel> <destination>   put the latest build of one channel on another
#                                                            (the store's production channel is called "store")
#
# The release name is the game version string (v<date>-<sha>); it goes into the release notes.  The APK must be the
# release-signed, non-debuggable build.
#
# Environment:
#   META_APP_ID, META_APP_SECRET  the app's id and secret (Developer Dashboard > the app > API) (required)
#   META_CHANNEL                  channel an upload goes to (default alpha)
#   META_AGE_GROUP                TEENS_AND_ADULTS (default) | MIXED_AGES | CHILDREN.  Without an age group Meta keeps
#                                 an upload as a draft that has to be published by hand on the dashboard.
#   META_NOTES                    release notes for the upload (default: the release name)
#   META_WAIT                     1: wait for Meta's malware / security checks of the upload and fail if they fail
#   META_UTIL                     path to ovr-platform-util (default: downloaded, see below)
#   META_UTIL_DIR                 where the downloaded utility is kept (default ~/.cache/ovr-platform-util)
#
# The utility is Meta's Linux build, downloaded from the link on Meta's reference page and checked against the SHA-256 in
# tools/ci/ovr-platform-util.sha256 (it is the program that is handed the app secret, so a changed download must be looked
# at before it is trusted: when Meta ships a new one this stops with the new hash; put it in the file to accept it).
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
UTIL_URL='https://www.oculus.com/download_app/?id=5159709737372459&access_token=OC%7C5159709737372459%7C'
PIN_FILE="$HERE/ovr-platform-util.sha256"

die() { echo "meta-publish: $*" >&2; exit 1; }

# the utility: META_UTIL, or Meta's download, checked against the pinned hash
find_util() {
  local dir bin want got try
  if [ -n "${META_UTIL:-}" ]; then
    [ -x "$META_UTIL" ] || die "META_UTIL=$META_UTIL is not an executable file"
    echo "$META_UTIL"; return
  fi
  dir="${META_UTIL_DIR:-${XDG_CACHE_HOME:-$HOME/.cache}/ovr-platform-util}"
  bin="$dir/ovr-platform-util"
  want="$(tr -d ' \t\r\n' < "$PIN_FILE" 2>/dev/null || true)"
  [ -n "$want" ] || die "$PIN_FILE is missing or empty"
  if [ -x "$bin" ] && [ "$(sha256sum "$bin" | cut -d' ' -f1)" = "$want" ]; then
    echo "$bin"; return
  fi
  mkdir -p "$dir"
  for try in 1 2 3; do
    echo "meta-publish: downloading ovr-platform-util (try $try)" >&2
    if curl -fsSL --retry 2 -m 600 -o "$bin.part" "$UTIL_URL"; then
      got="$(sha256sum "$bin.part" | cut -d' ' -f1)"
      if [ "$got" = "$want" ]; then
        chmod 755 "$bin.part"; mv "$bin.part" "$bin"; echo "$bin"; return
      fi
      rm -f "$bin.part"
      die "the download's SHA-256 is $got, not the pinned $want: Meta has changed the utility.  Check it, then put the new hash in $PIN_FILE"
    fi
    sleep 5
  done
  die "could not download ovr-platform-util"
}

need_creds() {
  [ -n "${META_APP_ID:-}" ]     || die "META_APP_ID is not set"
  [ -n "${META_APP_SECRET:-}" ] || die "META_APP_SECRET is not set"
}

# run the utility (the workflow masks the secret in the log; the utility's exit status is the result)
run_util() {
  local util="$1" rc; shift
  set +e
  "$util" "$@"
  rc=$?
  set -e
  [ "$rc" = 0 ] || die "ovr-platform-util failed with exit code $rc"
}

cmd="${1:-}"; shift || true
case "$cmd" in
  upload)
    apk="${1:?usage: meta-publish.sh upload <file.apk> <release-name>}"; name="${2:?usage: meta-publish.sh upload <file.apk> <release-name>}"
    [ -s "$apk" ] || die "$apk is missing or empty"
    need_creds
    util="$(find_util)"
    channel="${META_CHANNEL:-alpha}"
    args=(upload-quest-build --app-id "$META_APP_ID" --app-secret "$META_APP_SECRET" --apk "$apk" --channel "$channel"
          --notes "${META_NOTES:-$name}" --disable-progress-bar)
    [ -n "${META_AGE_GROUP-TEENS_AND_ADULTS}" ] && args+=(--age-group "${META_AGE_GROUP-TEENS_AND_ADULTS}")
    [ "${META_WAIT:-0}" = 1 ] && args+=(--wait-for-postprocessing)
    echo "meta-publish: uploading $(basename "$apk") ($name) to the $channel channel of app $META_APP_ID"
    run_util "$util" "${args[@]}"
    echo "meta-publish: uploaded $name to $channel"
    ;;
  promote)
    src="${1:?usage: meta-publish.sh promote <source-channel> <destination-channel>}"; dst="${2:?usage: meta-publish.sh promote <source-channel> <destination-channel>}"
    need_creds
    util="$(find_util)"
    args=(set-release-channel-build --app-id "$META_APP_ID" --app-secret "$META_APP_SECRET" --source-channel "$src" --destination-channel "$dst")
    [ -n "${META_AGE_GROUP-TEENS_AND_ADULTS}" ] && args+=(--age-group "${META_AGE_GROUP-TEENS_AND_ADULTS}")
    echo "meta-publish: putting the latest $src build of app $META_APP_ID on the $dst channel"
    run_util "$util" "${args[@]}"
    echo "meta-publish: $dst now serves the latest $src build"
    ;;
  *)
    sed -n '2,12p' "$0" >&2
    exit 2
    ;;
esac
