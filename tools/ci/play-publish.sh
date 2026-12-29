#!/usr/bin/env bash
# Publishes the Android app bundle to Google Play with the Google Play Developer API (androidpublisher v3).
#
#   play-publish.sh upload  <file.aab> <release-name>   upload the bundle and put it on the internal track
#   play-publish.sh promote <release-name> [track]      move the release of that name from the internal track
#                                                       to another track (default: production)
#
# The release name is the game version string (v<date>-<sha>), so a promotion in Kargo can name the release by the
# image tag it promotes.  Needs curl, jq and openssl.
#
# Environment:
#   PLAY_SERVICE_ACCOUNT_FILE  path to the service account's JSON key (required)
#   PLAY_PACKAGE               the app's package name (default com.s4ndmod.client)
#   PLAY_API_BASE              default https://androidpublisher.googleapis.com (a test points it at a local server)
#   PLAY_RELEASE_NOTES         release notes for the upload (default: the release name)
set -euo pipefail

PACKAGE="${PLAY_PACKAGE:-com.s4ndmod.client}"
API="${PLAY_API_BASE:-https://androidpublisher.googleapis.com}"
SA="${PLAY_SERVICE_ACCOUNT_FILE:?PLAY_SERVICE_ACCOUNT_FILE is not set}"
[ -s "$SA" ] || { echo "play-publish: $SA is missing or empty" >&2; exit 1; }

b64url() { openssl base64 -A | tr '+/' '-_' | tr -d '='; }

# An OAuth access token for the service account: sign a JWT with its private key and trade it at its token_uri.
access_token() {
  local now exp hdr claim sig key tok_uri email resp
  email="$(jq -r .client_email "$SA")"
  tok_uri="$(jq -r '.token_uri // "https://oauth2.googleapis.com/token"' "$SA")"
  now="$(date +%s)"; exp=$((now + 3000))
  hdr="$(printf '{"alg":"RS256","typ":"JWT"}' | b64url)"
  claim="$(jq -nc --arg iss "$email" --arg aud "$tok_uri" --argjson iat "$now" --argjson exp "$exp" \
    '{iss:$iss, scope:"https://www.googleapis.com/auth/androidpublisher", aud:$aud, iat:$iat, exp:$exp}' | b64url)"
  key="$(mktemp)"; trap 'rm -f "$key"' RETURN
  chmod 600 "$key"; jq -r .private_key "$SA" > "$key"
  sig="$(printf '%s.%s' "$hdr" "$claim" | openssl dgst -sha256 -sign "$key" -binary | b64url)"
  resp="$(curl -fsS -X POST "$tok_uri" \
    --data-urlencode "grant_type=urn:ietf:params:oauth:grant-type:jwt-bearer" \
    --data-urlencode "assertion=$hdr.$claim.$sig")"
  jq -er .access_token <<<"$resp"
}

# api METHOD PATH [curl args...]  (the token is in $TOKEN; the reply body goes to stdout, errors show Google's message)
api() {
  local method="$1" path="$2"; shift 2
  local out code
  out="$(mktemp)"
  code="$(curl -sS -o "$out" -w '%{http_code}' -X "$method" -H "Authorization: Bearer $TOKEN" "$@" "$API$path")"
  if [ "${code:0:1}" != 2 ]; then
    echo "play-publish: $method $path -> HTTP $code" >&2
    jq -r '.error.message // .' "$out" >&2 2>/dev/null || cat "$out" >&2
    rm -f "$out"; return 1
  fi
  cat "$out"; rm -f "$out"
}

new_edit()    { api POST "/androidpublisher/v3/applications/$PACKAGE/edits" -H 'Content-Type: application/json' -d '{}' | jq -er .id; }
commit_edit() { api POST "/androidpublisher/v3/applications/$PACKAGE/edits/$1:commit" >/dev/null; }

cmd="${1:-}"; shift || true
TOKEN="$(access_token)"

case "$cmd" in
  upload)
    aab="${1:?usage: play-publish.sh upload <file.aab> <release-name>}"; name="${2:?release name missing}"
    [ -s "$aab" ] || { echo "play-publish: $aab is missing or empty" >&2; exit 1; }
    edit="$(new_edit)"
    echo "uploading $aab ($(du -h "$aab" | cut -f1)) as release $name"
    code="$(api POST "/upload/androidpublisher/v3/applications/$PACKAGE/edits/$edit/bundles?uploadType=media" \
      -H 'Content-Type: application/octet-stream' --data-binary @"$aab" | jq -er .versionCode)"
    echo "Play accepted it as version code $code"
    notes="${PLAY_RELEASE_NOTES:-$name}"
    status=completed
    for attempt in 1 2; do
      body="$(jq -nc --arg name "$name" --argjson code "$code" --arg notes "$notes" --arg status "$status" \
        '{track:"internal", releases:[{name:$name, versionCodes:[($code|tostring)], status:$status,
           releaseNotes:[{language:"en-US", text:$notes}]}]}')"
      err="$(mktemp)"
      if api PUT "/androidpublisher/v3/applications/$PACKAGE/edits/$edit/tracks/internal" \
           -H 'Content-Type: application/json' -d "$body" >/dev/null 2>"$err"; then rm -f "$err"; break; fi
      cat "$err" >&2
      # An app that Play still counts as a draft only takes draft releases: leave it as a draft to roll out in the Console.
      if [ "$attempt" = 1 ] && grep -qi 'draft app' "$err"; then
        rm -f "$err"; status=draft; echo "play-publish: Play wants a draft release for this app; retrying as a draft" >&2; continue
      fi
      rm -f "$err"; exit 1
    done
    commit_edit "$edit"
    if [ "$status" = draft ]; then
      echo "release $name is uploaded as a DRAFT: open Internal testing in the Play Console and roll it out"
    else
      echo "release $name is live on the internal testing track"
    fi
    ;;
  promote)
    name="${1:?usage: play-publish.sh promote <release-name> [track]}"; to="${2:-production}"
    edit="$(new_edit)"
    rel="$(api GET "/androidpublisher/v3/applications/$PACKAGE/edits/$edit/tracks/internal" \
      | jq -c --arg name "$name" '[.releases[]? | select(.name == $name)][0] // empty')"
    [ -n "$rel" ] || { echo "play-publish: no release named $name on the internal track" >&2; exit 1; }
    body="$(jq -nc --arg to "$to" --argjson rel "$rel" '{track:$to, releases:[$rel | .status="completed"]}')"
    api PUT "/androidpublisher/v3/applications/$PACKAGE/edits/$edit/tracks/$to" \
      -H 'Content-Type: application/json' -d "$body" >/dev/null
    commit_edit "$edit"
    echo "release $name is now on the $to track"
    ;;
  *)
    echo "usage: play-publish.sh upload <file.aab> <release-name> | promote <release-name> [track]" >&2; exit 2 ;;
esac
