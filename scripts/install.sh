#!/usr/bin/env bash
# Hermes installer.
#
# Installs Hermes and, one question at a time, the pieces around it: the
# Hermes-KMS virtual display driver, what experimental isolated sessions need
# (including Hermes' own Gamescope build), and streaming the login screen
# before anyone has logged in. Nothing optional is installed without asking.
#
# Run it as the user Hermes will stream for, not as root; it asks sudo for the
# steps that need it:
#
#   curl -fsSL https://raw.githubusercontent.com/Open-Pantheon/Hermes/main/scripts/install.sh | bash
#
# or, from a checkout, `scripts/install.sh --help` for the options.
set -euo pipefail

HERMES_REPO="Open-Pantheon/Hermes"
KMS_REPO="Open-Pantheon/Hermes-KMS"
KMS_RELEASE="v0.4.1"  # Stable release matching Hermes 0.8.0 and current nightlies / UAPI 14
KMS_DEVELOPMENT_BRANCH="main"
GAMESCOPE_REPO="Open-Pantheon/hermescope"
GAMESCOPE_BRANCH="hermes"
GAMESCOPE_RELEASE="hermes-nightly"
GAMESCOPE_SOURCE_PREFIX="/opt/hermes-gamescope"
CARD_BROKER_ALLOW="/etc/hermes/card-broker.allow"
SESSION_BROKER_ALLOW="/etc/hermes/session-broker.allow"

ASSUME_YES=0
DRY_RUN=0
CHANNEL="release"
MODE="install"

# What was decided, for the summary and for steps that depend on each other.
did_kms=0
kms_ready=0
broker_from_source=0
did_kwin_virtual=0
did_broker=0
did_isolated=0
did_gamescope=0
did_card_broker=0
did_session_broker=0
did_prelogin=0
isolation_method_note=""
need_reboot=0
config_changed=0
config_backed_up=0
service_was_active=0
updated_hermes=0
updated_kms=0
updated_gamescope=0
updated_evdi=0
kms_source_dir=""
kms_fedora_broker_rpm=""
kms_expected_version="${KMS_RELEASE#v}"
notes=()

# ---------------------------------------------------------------------------
# Output and questions

if [ -t 1 ]; then
  bold=$'\e[1m' dim=$'\e[2m' red=$'\e[31m' green=$'\e[32m' yellow=$'\e[33m' reset=$'\e[0m'
else
  bold='' dim='' red='' green='' yellow='' reset=''
fi

step() { printf '\n%s==> %s%s\n' "$bold" "$*" "$reset"; }
info() { printf '    %s\n' "$*"; }
ok() { printf '    %s%s%s\n' "$green" "$*" "$reset"; }
warn() { printf '    %s%s%s\n' "$yellow" "$*" "$reset" >&2; }
die() {
  printf '%serror:%s %s\n' "$red" "$reset" "$*" >&2
  exit 1
}

# Explanations are printed as a block, so a question is never asked about
# something the user has not been told about.
explain() {
  local line
  while IFS= read -r line; do
    printf '    %s%s%s\n' "$dim" "$line" "$reset"
  done
}

# ask "Question" y|n -> 0 for yes. Reads the terminal even when the script
# itself arrives on stdin (curl | bash); with --yes, or with no terminal at
# all, the default is taken and said.
ask() {
  local question=$1 default=$2 hint answer
  [ "$default" = y ] && hint='[Y/n]' || hint='[y/N]'
  if [ "$ASSUME_YES" = 1 ] || ! { : </dev/tty; } 2>/dev/null; then
    printf '    %s %s %s\n' "$question" "$hint" "$default"
    [ "$default" = y ]
    return
  fi
  while true; do
    printf '    %s%s%s %s ' "$bold" "$question" "$reset" "$hint"
    IFS= read -r answer </dev/tty || answer=''
    answer=${answer:-$default}
    case "${answer,,}" in
      y | yes) return 0 ;;
      n | no) return 1 ;;
    esac
  done
}

# Commands are shown before they run, and only shown with --dry-run.
run() {
  printf '    %s$ %s%s\n' "$dim" "$*" "$reset"
  [ "$DRY_RUN" = 1 ] || "$@"
}

as_root() {
  if [ "$(id -u)" -eq 0 ]; then
    run "$@"
  else
    run sudo "$@"
  fi
}

# ---------------------------------------------------------------------------
# The machine

usage() {
  cat <<EOF
Usage: install.sh [options]

Installs or updates Hermes and its existing ecosystem components.

Options:
  --update    update installed Hermes and existing components only
  --prelogin-access
              grant this account read access to the existing Hermes-KMS host
              render node for pre-login streaming
  --nightly   install the rolling nightly build of main instead of the
              latest release (the default Hermes-KMS release is ${KMS_RELEASE})
  --yes       take the default answer to every question (optional pieces
              that default to no stay off)
  --dry-run   show what would run without changing anything
  -h, --help  show this help

Environment:
  GITHUB_TOKEN or GH_TOKEN
              read release metadata with your own GitHub API quota instead
              of the anonymous one (60 requests an hour per address)
EOF
}

distro=""
distro_version=""

detect_distro() {
  [ -r /etc/os-release ] || die "cannot read /etc/os-release; this installer supports Arch, CachyOS, Ubuntu and Fedora."
  # shellcheck disable=SC1091
  . /etc/os-release
  local ids=" ${ID:-} ${ID_LIKE:-} "
  distro_version=${VERSION_ID:-}
  case "$ids" in
    *" arch "* | *" cachyos "*) distro=arch ;;
    *" fedora "*) distro=fedora ;;
    *" ubuntu "*) distro=ubuntu ;;
    *) die "${PRETTY_NAME:-this distribution} is not supported here. Hermes packages exist for Arch/CachyOS, Ubuntu 24.04/26.04 and Fedora 43/44/45; see https://github.com/${HERMES_REPO}#installing." ;;
  esac
  # Derivatives report their own VERSION_ID; the packages follow the base.
  if [ "$distro" = ubuntu ] && [ "${ID:-}" != ubuntu ] && [ -n "${UBUNTU_CODENAME:-}" ]; then
    case "$UBUNTU_CODENAME" in
      noble) distro_version=24.04 ;;
      resolute) distro_version=26.04 ;;
    esac
  fi
}

pkg_install() {
  case "$distro" in
    arch) as_root pacman -S --needed --noconfirm "$@" ;;
    ubuntu) as_root apt-get install -y "$@" ;;
    fedora) as_root dnf install -y "$@" ;;
  esac
}

install_local_package() {
  case "$distro" in
    arch) as_root pacman -U --noconfirm "$@" ;;
    ubuntu) as_root apt-get install -y "$@" ;;
    fedora) as_root dnf install -y "$@" ;;
  esac
}

workdir=""
cleanup() {
  [ -z "$workdir" ] || rm -rf -- "$workdir"
}
trap cleanup EXIT

# GitHub API reads. Without a token the anonymous limit (60 requests an hour
# per address) applies; GITHUB_TOKEN or GH_TOKEN raises it. The header goes
# through stdin so the token never appears in the process list.
github_api() {
  local url=$1 token=${GITHUB_TOKEN:-${GH_TOKEN:-}}
  if [ -n "$token" ]; then
    printf 'Authorization: Bearer %s\n' "$token" |
      curl -fsSL -H 'Accept: application/vnd.github+json' -H @- "$url"
  else
    curl -fsSL -H 'Accept: application/vnd.github+json' "$url"
  fi
}

# GitHub publishes a SHA-256 digest for every release asset. Remember the
# digest of each download URL so the download can be checked against it.
# Each asset object starts with its own API url, which is the boundary used
# to pair a digest with its download URL whatever order the fields come in.
record_asset_digests() {
  [ -n "$workdir" ] && [ -d "$workdir" ] || return 0
  printf '%s\n' "$1" |
    grep -oE '"(url|digest|browser_download_url)": *("[^"]*"|null)' |
    awk -F '"' '
      function flush() {
        if (download != "" && digest ~ /^sha256:[0-9a-fA-F]{64}$/) print download, substr(digest, 8)
        download = ""; digest = ""
      }
      $2 == "url" && $4 ~ "/releases/assets/[0-9]+$" { flush(); next }
      $2 == "digest" { digest = $4; next }
      $2 == "browser_download_url" { download = $4 }
      END { flush() }
    ' >>"${workdir}/asset-digests" || true
}

asset_digest() {
  local url=$1 file="${workdir}/asset-digests"
  [ -n "$workdir" ] && [ -f "$file" ] || return 0
  awk -v url="$url" '$1 == url { digest = $2 } END { if (digest != "") print tolower(digest) }' "$file"
}

# The download URLs of a release's assets, one per line.
release_assets() {
  local repo=$1 tag=$2 url json
  if [ "$tag" = latest ]; then
    url="https://api.github.com/repos/${repo}/releases/latest"
  else
    url="https://api.github.com/repos/${repo}/releases/tags/${tag}"
  fi
  if ! json=$(github_api "$url"); then
    warn "Could not read the ${tag} release of ${repo} from the GitHub API."
    if [ -z "${GITHUB_TOKEN:-${GH_TOKEN:-}}" ]; then
      warn "Anonymous API use is limited to 60 requests an hour; export GITHUB_TOKEN to use your own quota."
    fi
    return 1
  fi
  record_asset_digests "$json"
  printf '%s\n' "$json" | grep -o '"browser_download_url": *"[^"]*"' | sed 's/.*"\(https[^"]*\)"$/\1/'
}

download() {
  local url=$1 dest=$2
  run curl -fL --progress-bar -o "$dest" "$url"
}

# Download a release asset and check it against the digest GitHub published
# for it. Releases that predate asset digests are still accepted over HTTPS.
download_verified() {
  local url=$1 dest=$2 expected actual
  download "$url" "$dest"
  [ "$DRY_RUN" = 1 ] && return 0
  expected=$(asset_digest "$url")
  if [ -z "$expected" ]; then
    warn "GitHub published no SHA-256 digest for ${dest##*/}; relying on HTTPS alone."
    return 0
  fi
  actual=$(sha256sum "$dest")
  actual=${actual%% *}
  [ "$actual" = "$expected" ] || die "Checksum mismatch for ${dest##*/} against GitHub's published digest; aborting."
  ok "Verified ${dest##*/} against GitHub's published SHA-256 digest."
}

kernel_headers_package() {
  case "$distro" in
    arch)
      # Arch kernels record the package they came from.
      local base
      base=$(cat "/usr/lib/modules/$(uname -r)/pkgbase" 2>/dev/null || echo linux)
      echo "${base}-headers"
      ;;
    ubuntu) echo "linux-headers-$(uname -r)" ;;
    fedora) echo "kernel-devel-$(uname -r)" ;;
  esac
}

# Gamescope's wlroots needs newer libwayland, libdrm and libxkbcommon than
# Ubuntu 24.04 ships, so neither a package nor a source build of Hermes'
# Gamescope exists there.
gamescope_unavailable() {
  [ "$distro" = ubuntu ] && [ "$distro_version" = 24.04 ]
}

config_file() {
  echo "${XDG_CONFIG_HOME:-$HOME/.config}/hermes/hermes.conf"
}

# The value of key in Hermes' config, the last assignment winning as it does
# in Hermes; empty when unset.
config_value() {
  local key=$1 file
  file=$(config_file)
  [ -f "$file" ] || return 0
  sed -n -E "s/^[[:space:]]*${key}[[:space:]]*=[[:space:]]*//p" "$file" |
    tail -n1 | sed -E 's/[[:space:]]+$//'
}

# Hermes' own boolean parsing: true, yes, enable(d), on, or anything with a 1.
config_flag_enabled() {
  local value
  value=$(config_value "$1")
  case "${value,,}" in
    true | yes | enable | enabled | on | *1*) return 0 ;;
  esac
  return 1
}

# Set key = value in Hermes' config, replacing an existing line for the key.
# Preserve user configuration, avoid repeated writes, and back up once.
set_config() {
  local key=$1 value=$2 file backup
  file=$(config_file)
  printf '    %s%s: %s = %s%s\n' "$dim" "$file" "$key" "$value" "$reset"
  [ "$DRY_RUN" = 1 ] && return 0
  if [ -L "$file" ]; then
    warn "Refusing to edit symlinked configuration: $file"
    return 1
  fi
  mkdir -p "$(dirname "$file")"
  if [ -f "$file" ] && grep -Eq "^[[:space:]]*${key}[[:space:]]*=[[:space:]]*${value}[[:space:]]*$" "$file"; then
    return 0
  fi
  if [ -f "$file" ] && [ "$config_backed_up" = 0 ]; then
    backup=$(mktemp "${file}.bak.XXXXXXXX")
    cp -p -- "$file" "$backup"
    ok "Backed up Hermes configuration to $backup"
    config_backed_up=1
  fi
  touch "$file"
  if grep -Eq "^[[:space:]]*${key}[[:space:]]*=" "$file"; then
    sed -i -E "s|^[[:space:]]*${key}[[:space:]]*=.*|${key} = ${value}|" "$file"
  else
    printf '%s = %s\n' "$key" "$value" >>"$file"
  fi
  config_changed=1
}


# The file name in a download URL, percent-decoded: GitHub writes the "+" of
# a nightly version (0.7.0+38c8825) as %2B, and the package manager reports
# the version with the "+".
url_basename() {
  local name=${1##*/}
  printf '%b\n' "${name//%/\\x}"
}

release_asset_url() {
  local assets=$1 pattern=$2
  printf '%s\n' "$assets" | grep -E "$pattern" | head -n1 || true
}

# The native Hermes-KMS package of the pinned release: core (the DKMS module)
# or broker (the private-seat helper). Fedora's are noarch DKMS packages that
# only depend on dkms, acl, kmod, make and gcc, so when the release has no
# build for this Fedora release, another Fedora build of the same version is
# the same package; dnf still resolves its dependencies before installing.
kms_package_url() {
  local assets=$1 kind=$2 name url
  case "$kind" in
    core) name=hermes-kms-dkms ;;
    broker) name=hermes-kms-seatd ;;
    *) return 1 ;;
  esac
  case "$distro" in
    arch) release_asset_url "$assets" "/${name}-git-[0-9][^/]*-any[.]pkg[.]tar[.]zst$" ;;
    ubuntu) release_asset_url "$assets" "/${name}_[0-9][^/]*_all[.]deb$" ;;
    fedora)
      url=$(release_asset_url "$assets" "/${name}-[0-9][^/]*[.]fc${distro_version}[.]noarch[.]rpm$")
      if [ -z "$url" ]; then
        url=$(release_asset_url "$assets" "/${name}-[0-9][^/]*[.]fc[0-9]+[.]noarch[.]rpm$")
        if [ -n "$url" ]; then
          info "No Fedora ${distro_version} build of ${name} ${KMS_RELEASE}; using $(url_basename "$url") (noarch, same release)." >&2
        fi
      fi
      printf '%s\n' "$url"
      ;;
  esac
}

download_checked_kms() {
  local assets=$1 url=$2 dest=$3 checksum_url checksum_file expected actual
  checksum_url=$(release_asset_url "$assets" '/SHA256SUMS$')
  [ -n "$checksum_url" ] || die "No SHA256SUMS in Hermes-KMS ${KMS_RELEASE}."
  download "$url" "$dest"
  checksum_file="${workdir}/kms-SHA256SUMS"
  download "$checksum_url" "$checksum_file"
  [ "$DRY_RUN" = 1 ] && return 0
  expected=$(awk -v filename="${dest##*/}" '$2 == filename || $2 == "*" filename {print $1; exit}' "$checksum_file")
  [ "${#expected}" -eq 64 ] || die "Missing SHA-256 checksum for ${dest##*/}."
  actual=$(sha256sum "$dest")
  [ "${actual%% *}" = "$expected" ] || die "Checksum mismatch for ${dest##*/}; aborting."
  ok "Verified ${dest##*/} against the release checksums."
}

# DKMS checks must match the complete version and running kernel.
has_kms_installed() {
  [ "$DRY_RUN" = 0 ] || return 1
  command -v dkms >/dev/null 2>&1 || return 1
  dkms status -m hermes-kms 2>/dev/null | awk -F '[/,:]' \
    -v expected_version="$kms_expected_version" -v expected_kernel="$(uname -r)" \
    -v family="$distro" -v source="$broker_from_source" '
    $1 == "hermes-kms" {
      # Arch -git packages use 0.4.1.rN.gSHA; other packages use 0.4.1.
      expected_prefix = expected_version
      gsub(/[.]/, "[.]", expected_prefix)
      version_ok = $2 == expected_version ||
                   (source == 0 && family == "arch" && $2 ~ ("^" expected_prefix "[.]r[0-9]+[.]g[0-9a-fA-F]+$"))
      kernel = $3
      state = $NF
      gsub(/^[[:space:]]+|[[:space:]]+$/, "", kernel)
      gsub(/^[[:space:]]+|[[:space:]]+$/, "", state)
      if (version_ok && kernel == expected_kernel && state ~ /^installed([[:space:]]|$)/) found = 1
    }
    END { exit !found }'
}

verify_kms_installed() {
  [ "$DRY_RUN" = 1 ] && return 0
  if ! has_kms_installed; then
    warn "DKMS does not report hermes-kms $kms_expected_version installed for $(uname -r)."
    warn "Inspect: dkms status -m hermes-kms"
    return 1
  fi
  ok "Hermes-KMS DKMS $kms_expected_version installed for $(uname -r)."
}

# Report a known blocker without asking the kernel to load a graphics driver.
# DKMS may use a non-default certificate. Only report an unenrolled default
# MOK when its serial matches the key ID embedded in this module's signature.
kms_secure_boot_problem() {
  [ "$DRY_RUN" = 0 ] || return 1
  command -v mokutil >/dev/null 2>&1 && command -v modinfo >/dev/null 2>&1 || return 1
  LC_ALL=C mokutil --sb-state 2>/dev/null | grep -qi '^SecureBoot enabled' || return 1
  local module_file signer key_id cert serial status
  module_file=$(modinfo -F filename hermes_kms 2>/dev/null) || return 1
  signer=$(modinfo -F signer "$module_file" 2>/dev/null) || return 1
  if [ -z "$signer" ]; then
    printf '%s\n' "Secure Boot is enabled and the installed Hermes-KMS module is unsigned. Sign it with a trusted key and rebuild before testing."
    return 0
  fi
  command -v openssl >/dev/null 2>&1 || return 1
  key_id=$(modinfo -F sig_key "$module_file" 2>/dev/null) || return 1
  key_id=${key_id//:/}
  [ -n "$key_id" ] || return 1
  for cert in /var/lib/dkms/mok.pub /var/lib/shim-signed/mok/MOK.der; do
    [ -r "$cert" ] || continue
    serial=$(openssl x509 -inform DER -in "$cert" -noout -serial 2>/dev/null) || continue
    serial=${serial#serial=}
    [ "${serial^^}" = "${key_id^^}" ] || continue
    # mokutil releases do not all use the same exit status for --test-key.
    status=$(LC_ALL=C mokutil --test-key "$cert" 2>&1 || true)
    if grep -Fxq "$cert is not enrolled" <<<"$status"; then
      printf '%s\n' "Secure Boot is enabled and the Hermes-KMS signing certificate is not enrolled ($cert). Enroll it through your distribution's MOK workflow or rebuild with an enrolled key before testing."
      return 0
    fi
  done
  return 1
}

kms_runtime_diagnostics() {
  [ "$DRY_RUN" = 1 ] && return 0
  if [ -d /sys/module/hermes_kms ]; then
    ok "Hermes-KMS module is loaded."
  elif [ "$need_reboot" = 1 ]; then
    warn "Hermes-KMS is installed but not loaded. Reboot before testing."
  else
    warn "Hermes-KMS is installed but not loaded; inspect modprobe hermes_kms and journalctl -k."
  fi
  if command -v modinfo >/dev/null 2>&1; then
    local mod_version
    mod_version=$(modinfo -F version hermes_kms 2>/dev/null || true)
    if [ -n "$mod_version" ] && [ "$mod_version" != "$kms_expected_version" ]; then
      warn "Module on disk reports $mod_version (expected $kms_expected_version)."
    fi
  fi
  local signing_problem
  if signing_problem=$(kms_secure_boot_problem); then
    warn "$signing_problem"
  elif command -v mokutil >/dev/null 2>&1 &&
       LC_ALL=C mokutil --sb-state 2>/dev/null | grep -qi '^SecureBoot enabled' &&
       [ ! -d /sys/module/hermes_kms ]; then
    warn "Secure Boot is enabled. DKMS may require signing and MOK enrollment."
  fi
  if [ "$distro" = fedora ] && [ "$(config_value virtual_display_backend)" = hermes_kms ] &&
     [ -f /usr/lib/modules-load.d/61-hermes-evdi.conf ] && ! has_evdi_installed; then
    info "Fedora may log a module-load failure for missing EVDI. Hermes-KMS is selected, so check Hermes-KMS separately; EVDI is optional."
  fi
}


# The package manager is authoritative; the digest cache avoids repeated
# installation of rolling assets which may keep the same version string.
installer_state_dir() {
  printf '%s\n' "${XDG_STATE_HOME:-$HOME/.local/state}/hermes/installer"
}

installed_package_version() {
  local pkg=$1
  case "$distro" in
    arch) command -v pacman >/dev/null 2>&1 || return 1
      pacman -Q "$pkg" 2>/dev/null | awk 'NR == 1 { print $2 }' ;;
    ubuntu) command -v dpkg-query >/dev/null 2>&1 || return 1
      dpkg-query -W -f='${Version}' "$pkg" 2>/dev/null ;;
    fedora) command -v rpm >/dev/null 2>&1 || return 1
      rpm -q --qf '%{VERSION}-%{RELEASE}\n' "$pkg" 2>/dev/null ;;
  esac
}

hermes_package_name() {
  case "$distro" in arch) echo hermes-streaming ;; *) echo hermes ;; esac
}

# Release asset patterns. The version must start with a digit: the Arch
# release also carries hermes-streaming-debug (and the Gamescope fork may
# carry gamescope-hermes-debug), which a bare prefix match would pick up.
hermes_package_pattern() {
  case "$distro" in
    arch) echo '/hermes-streaming-[0-9][^/]*-x86_64[.]pkg[.]tar[.]zst$' ;;
    ubuntu) echo "/hermes_[0-9][^/]*_ubuntu${distro_version//./[.]}_amd64[.]deb$" ;;
    fedora) echo "/hermes-[0-9][^/]*[.]fc${distro_version}[.]x86_64[.]rpm$" ;;
  esac
}
gamescope_package_pattern() {
  case "$distro" in
    arch) echo '/gamescope-hermes-[0-9][^/]*-x86_64[.]pkg[.]tar[.]zst$' ;;
    ubuntu) echo "/gamescope-hermes_[0-9][^/]*_ubuntu${distro_version//./[.]}_amd64[.]deb$" ;;
    fedora) echo "/gamescope-hermes-[0-9][^/]*[.]fc${distro_version}[.]x86_64[.]rpm$" ;;
  esac
}

gamescope_asset_version() {
  local name
  name=$(url_basename "$1")
  case "$distro" in
    arch)
      [[ "$name" == gamescope-hermes-[0-9]*-x86_64.pkg.tar.zst ]] || return 1
      name=${name#gamescope-hermes-}
      echo "${name%-x86_64.pkg.tar.zst}"
      ;;
    ubuntu)
      [[ "$name" == gamescope-hermes_[0-9]*_ubuntu${distro_version}_amd64.deb ]] || return 1
      name=${name#gamescope-hermes_}
      echo "${name%_ubuntu${distro_version}_amd64.deb}"
      ;;
    fedora)
      [[ "$name" == gamescope-hermes-[0-9]*.fc${distro_version}.x86_64.rpm ]] || return 1
      name=${name#gamescope-hermes-}
      echo "${name%.x86_64.rpm}"
      ;;
  esac
}

kms_core_package_name() {
  case "$distro" in arch) echo hermes-kms-dkms-git ;; *) echo hermes-kms-dkms ;; esac
}
kms_broker_package_name() {
  case "$distro" in arch) echo hermes-kms-seatd-git ;; *) echo hermes-kms-seatd ;; esac
}

gamescope_package_name() { echo gamescope-hermes; }

hermes_asset_version() {
  local name
  name=$(url_basename "$1")
  case "$distro" in
    arch) [[ "$name" == hermes-streaming-[0-9]*-x86_64.pkg.tar.zst ]] || return 1
      name=${name#hermes-streaming-}
      echo "${name%-x86_64.pkg.tar.zst}" ;;
    ubuntu) [[ "$name" == hermes_[0-9]*_ubuntu${distro_version}_amd64.deb ]] || return 1
      name=${name#hermes_}
      echo "${name%_ubuntu${distro_version}_amd64.deb}" ;;
    fedora) [[ "$name" == hermes-[0-9]*.fc${distro_version}.x86_64.rpm ]] || return 1
      name=${name#hermes-}
      echo "${name%.x86_64.rpm}" ;;
  esac
}

# Prints newer, older or same for candidate relative to installed version.
candidate_relation() {
  local installed=$1 candidate=$2 result first
  if [ "$installed" = "$candidate" ]; then echo same
  elif [ "$distro" = ubuntu ] && command -v dpkg >/dev/null 2>&1; then
    if dpkg --compare-versions "$candidate" gt "$installed"; then echo newer; else echo older; fi
  elif [ "$distro" = arch ] && command -v vercmp >/dev/null 2>&1; then
    result=$(vercmp "$candidate" "$installed")
    if [ "$result" -gt 0 ]; then echo newer
    elif [ "$result" -lt 0 ]; then echo older
    else echo same; fi
  else
    first=$(printf '%s\n%s\n' "$installed" "$candidate" | LC_ALL=C sort -V | head -n1)
    if [ "$first" = "$candidate" ]; then echo older; else echo newer; fi
  fi
}

cached_asset_matches() {
  local component=$1 digest=$2 file
  [ "$DRY_RUN" = 0 ] || return 1
  file="$(installer_state_dir)/${component}.sha256"
  [ -f "$file" ] && [ "$(cat "$file")" = "$digest" ]
}

remember_asset() {
  [ "$DRY_RUN" = 0 ] || return 0
  local component=$1 digest=$2 path
  path="$(installer_state_dir)/${component}.sha256"
  mkdir -p "$(dirname "$path")"
  [ ! -L "$path" ] || { warn "Refusing symlinked installer cache: $path"; return 1; }
  printf '%s\n' "$digest" >"$path"
}

backup_config_for_update() {
  [ "$DRY_RUN" = 0 ] || return 0
  [ "$config_backed_up" = 0 ] || return 0
  local file backup
  file=$(config_file)
  [ -f "$file" ] || return 0
  [ ! -L "$file" ] || { warn "Refusing symlinked Hermes configuration: $file"; return 1; }
  backup=$(mktemp "${file}.bak.XXXXXXXX")
  cp -p -- "$file" "$backup"
  config_backed_up=1
  ok "Preserved Hermes configuration at $backup"
}

kms_installed_version() {
  local version
  version=$(installed_package_version "$(kms_core_package_name)" || true)
  if [ -n "$version" ]; then echo "$version"; return 0; fi
  command -v dkms >/dev/null 2>&1 || return 1
  dkms status -m hermes-kms 2>/dev/null |
    awk -F '[/,:]' '$1 == "hermes-kms" && $2 != "" { print $2; exit }'
}

kms_base_version() {
  local version=$1
  if [[ "$version" =~ ^([0-9]+[.][0-9]+[.][0-9]+) ]]; then
    echo "${BASH_REMATCH[1]}"
  else
    echo "$version"
  fi
}

# The upstream source Makefile copies kernel/ into the registered DKMS source
# tree. Keep provenance there so a same-version package update cannot replace
# a development build just because the release and main use the same version.
kms_main_provenance() {
  local source_root=${1:-/usr/src} marker source version commit
  for marker in "$source_root"/hermes-kms-*/kernel/.hermes-installer-main; do
    [ -f "$marker" ] || continue
    source=${marker%/kernel/.hermes-installer-main}
    version=${source##*/hermes-kms-}
    if [[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] &&
      read -r commit <"$marker" && [[ "$commit" =~ ^[0-9a-f]{40}$ ]]; then
      printf '%s %s\n' "$version" "$commit"
      return 0
    fi
  done
  return 1
}

kms_source_version() {
  awk '$1 == "#define" {
    if ($2 == "HERMES_KMS_DRIVER_MAJOR" && $3 ~ /^[0-9]+$/) major = $3
    if ($2 == "HERMES_KMS_DRIVER_MINOR" && $3 ~ /^[0-9]+$/) minor = $3
    if ($2 == "HERMES_KMS_DRIVER_PATCH" && $3 ~ /^[0-9]+$/) patch = $3
  }
  END {
    if (major == "" || minor == "" || patch == "") exit 1
    printf "%s.%s.%s\n", major, minor, patch
  }' "$1/kernel/hermes-kms/hermes_kms.c"
}

keep_installed_kms_main() {
  local provenance commit
  provenance=$(kms_main_provenance) || return 1
  read -r kms_expected_version commit <<<"$provenance"
  broker_from_source=1
  info "Keeping Hermes-KMS $kms_expected_version from $KMS_DEVELOPMENT_BRANCH commit $commit. Choose the development source build again to refresh it."
  if has_kms_installed; then
    kms_ready=1
  else
    notes+=("The development Hermes-KMS build is not installed for $(uname -r); rebuild the selected source before testing.")
  fi
}

kms_has_native_packages() {
  [ -n "$(installed_package_version "$(kms_core_package_name)" || true)" ] ||
    [ -n "$(installed_package_version "$(kms_broker_package_name)" || true)" ]
}

can_install_kms_from_source() {
  local ref=$1
  kms_has_native_packages || return 0
  if [ "$distro" = fedora ] && [ "$ref" = "$KMS_DEVELOPMENT_BRANCH" ]; then
    return 0
  fi
  warn "Hermes-KMS is package-managed. This source route cannot replace its native core and broker packages; the existing installation was left in place."
  return 1
}

# The tracked upstream spec owns the normal Fedora files and scriptlets. A
# same-base source checkout needs a unique package release and a forced DKMS
# build, since DKMS would otherwise reuse the release's cached compilation.
prepare_kms_source_spec() {
  local input=$1 destination=$2 release=$3 commit=$4 signature_guard
  signature_guard=$(cat <<'EOF'
# Keep the old on-disk module if this rebuild would change its signing key.
hermes_kms_replacement_key_matches() {
    [ -d /sys/firmware/efi ] || return 0
    if ! secure_boot_state=$(LC_ALL=C mokutil --sb-state 2>/dev/null); then
        echo 'Cannot verify Secure Boot state; keeping the previous Hermes-KMS module.' >&2
        return 1
    fi
    if printf '%s\n' "$secure_boot_state" | grep -qi '^SecureBoot disabled'; then
        return 0
    fi
    old_key=$(modinfo -F sig_key hermes_kms 2>/dev/null)
    for built in /var/lib/dkms/hermes-kms/%{version}/$(uname -r)/$(uname -m)/module/hermes_kms.ko*; do
        [ -f "$built" ] || continue
        new_key=$(modinfo -F sig_key "$built" 2>/dev/null)
        if [ -n "$old_key" ] && [ "$old_key" = "$new_key" ]; then
            return 0
        fi
    done
    echo 'Hermes-KMS signing key changed or is unavailable under Secure Boot; keeping the previous on-disk module.' >&2
    return 1
}
EOF
) || return 1
  awk -v release="$release" -v commit="$commit" -v signature_guard="$signature_guard" '
    $1 == "Release:" {
      print "Release:        " release "%{?dist}"
      releases++
      next
    }
    /^%install$/ { installing = 1 }
    installing && /^%posttrans$/ {
      print "echo " commit " > %{buildroot}/usr/src/hermes-kms-%{version}/kernel/.hermes-installer-main"
      print ""
      print
      print signature_guard
      installing = 0
      markers++
      next
    }
    building {
      if ($0 !~ /-k .*\|\|[[:space:]]*$/) exit 1
      print
      print "           ! hermes_kms_replacement_key_matches ||"
      building = 0
      guarded++
      next
    }
    /^[[:space:]]*if ! dkms build -m hermes-kms -v %\{version\}[[:space:]]*\\$/ {
      sub(/dkms build -m/, "dkms build --force -m")
      building = 1
    }
    { print }
    END { if (releases != 1 || markers != 1 || guarded != 1) exit 1 }
  ' "$input" > "$destination"
}

install_fedora_kms_source_packages() {
  local src=$1 commit=$2 core broker stamp release topdir payload spec
  local core_rpm broker_rpm candidate relation epoch kernel module_file dkms_file
  local -a packages
  if [ "$DRY_RUN" = 1 ]; then
    info "Dry-run: would prebuild Hermes-KMS, build matching Fedora RPMs from the checkout and upgrade the installed core and any installed broker together."
    return 0
  fi

  core=$(installed_package_version "$(kms_core_package_name)" || true)
  broker=$(installed_package_version "$(kms_broker_package_name)" || true)
  if [ -z "$core" ] || [ "$(kms_base_version "$core")" != "$kms_expected_version" ] ||
     { [ -n "$broker" ] && [ "$broker" != "$core" ]; }; then
    warn "This Fedora source replacement requires a matching core and broker package (if installed) and the same driver base version. Existing packages were left in place."
    return 1
  fi

  epoch=$(rpm -q --qf '%{EPOCHNUM}' "$(kms_core_package_name)") || return 1
  if [ -n "$broker" ]; then
    epoch+="$(rpm -q --qf '%{EPOCHNUM}' "$(kms_broker_package_name)")" || return 1
  fi
  if [ "$epoch" != 0 ] && [ "$epoch" != 00 ]; then
    warn "The installed Fedora Hermes-KMS packages have a custom RPM epoch. Existing packages were left in place."
    return 1
  fi

  # Build as the caller before letting the package manager replace anything.
  if ! run make -C "$src" modules; then
    warn "Hermes-KMS failed to compile. The installed Fedora packages were left in place."
    return 1
  fi
  if ! command -v rpmbuild >/dev/null 2>&1; then
    pkg_install rpm-build || return 1
  fi
  stamp=$(git -C "$src" show -s --format=%ct "$commit") || return 1
  [[ "$stamp" =~ ^[0-9]+$ ]] || return 1
  release="90.git.${stamp}.${commit:0:12}"
  topdir="${workdir}/hermes-kms-rpm"
  mkdir -p "$topdir"/{BUILD,RPMS,SOURCES,SPECS,tmp} || return 1
  payload="$topdir/SOURCES/Hermes-KMS-${kms_expected_version}.tar.gz"
  spec="$topdir/SPECS/hermes-kms.spec"
  # Archive tracked files, so the preflight module binaries never enter DKMS sources.
  git -C "$src" archive --format=tar.gz --prefix=Hermes-KMS/ -o "$payload" "$commit" || return 1
  if ! prepare_kms_source_spec "$src/packaging/rpm/hermes-kms.spec" "$spec" "$release" "$commit"; then
    warn "The upstream RPM spec changed; cannot safely prepare a source replacement."
    return 1
  fi
  run rpmbuild -bb --define "_topdir $topdir" --define "_tmppath $topdir/tmp" "$spec" || return 1
  core_rpm=$(find "$topdir/RPMS" -type f -name "hermes-kms-dkms-${kms_expected_version}-${release}*.rpm" -print) || return 1
  broker_rpm=$(find "$topdir/RPMS" -type f -name "hermes-kms-seatd-${kms_expected_version}-${release}*.rpm" -print) || return 1
  [ -f "$core_rpm" ] && [ -f "$broker_rpm" ] || return 1
  run rpm --checksig --nosignature "$core_rpm" "$broker_rpm" || return 1
  candidate=$(rpm -qp --qf '%{VERSION}-%{RELEASE}' "$core_rpm") || return 1
  # rpm's comparator understands RPM version rules. Keep package strings out
  # of the Lua expression unless they contain only valid version characters.
  [[ "$core" =~ ^[[:alnum:].+~_^:-]+$ && "$candidate" =~ ^[[:alnum:].+~_^:-]+$ ]] || return 1
  relation=$(rpm --eval "%{lua:print(rpm.vercmp(\"$candidate\", \"$core\"))}") || return 1
  if [ "$relation" = -1 ]; then
    warn "The locally built RPM would downgrade Hermes-KMS $core to $candidate. Existing packages were left in place."
    return 1
  fi
  packages=("$core_rpm")
  if [ -n "$broker" ]; then
    packages+=("$broker_rpm")
  fi
  if [ "$relation" = 0 ]; then
    if ! install_local_update_package "${packages[@]}"; then
      warn "Fedora could not reinstall the local development RPMs. Check DNF's output and local package-signing policy."
      return 1
    fi
  elif [ "$relation" = 1 ]; then
    if ! install_local_package "${packages[@]}"; then
      warn "Fedora could not install the local development RPMs. Check DNF's output and local package-signing policy."
      return 1
    fi
  else
    return 1
  fi
  if [ "$(installed_package_version "$(kms_core_package_name)" || true)" != "$candidate" ] ||
     { [ -n "$broker" ] && [ "$(installed_package_version "$(kms_broker_package_name)" || true)" != "$candidate" ]; }; then
    warn "The Fedora transaction did not install the matching development RPMs. Inspect the package-manager output."
    return 1
  fi
  # DKMS may label a same-version build installed even when its on-disk
  # copy was left intact. Check the copied module rather than the label alone.
  kernel=$(uname -r)
  module_file=$(modinfo -F filename hermes_kms 2>/dev/null) || return 1
  dkms_file="/var/lib/dkms/hermes-kms/$kms_expected_version/$kernel/$(uname -m)/module/${module_file##*/}"
  if ! cmp -s -- "$dkms_file" "$module_file"; then
    warn "The Fedora RPMs were installed, but the boot module does not match the new DKMS build. Inspect the DKMS and signing diagnostics before rebooting."
    return 1
  fi
  kms_fedora_broker_rpm="$broker_rpm"
  info "The development driver was rebuilt for $kernel. Other installed kernels keep their existing module builds."
}

install_kms_from_source() {
  local ref=$1 src="${workdir}/Hermes-KMS" commit=""
  can_install_kms_from_source "$ref" || return 1
  pkg_install git || return 1
  run git clone --depth 1 --single-branch --branch "$ref" "https://github.com/${KMS_REPO}.git" "$src" || return 1
  if [ "$ref" = "$KMS_DEVELOPMENT_BRANCH" ] && [ "$DRY_RUN" = 0 ]; then
    commit=$(git -C "$src" rev-parse --verify HEAD) || die "Cannot identify the cloned Hermes-KMS commit."
    [[ "$commit" =~ ^[0-9a-f]{40}$ ]] || die "Invalid Hermes-KMS commit ID."
    kms_expected_version=$(kms_source_version "$src") || die "Cannot determine the Hermes-KMS source version."
    info "Building Hermes-KMS $kms_expected_version from $ref commit $commit."
    printf '%s\n' "$commit" >"$src/kernel/.hermes-installer-main" || return 1
  fi

  # The broker, when requested, is installed from this same checkout.
  kms_source_dir="$src"
  broker_from_source=1
  if [ "$distro" = fedora ] && [ "$ref" = "$KMS_DEVELOPMENT_BRANCH" ] && kms_has_native_packages; then
    install_fedora_kms_source_packages "$src" "$commit"
    return
  fi
  if ! as_root make -C "$src" dkms-install; then
    if has_kms_installed; then
      warn "DKMS reports the driver installed, but the source install did not finish."
      kms_runtime_diagnostics
    fi
    return 1
  fi
}

# ---------------------------------------------------------------------------
# Steps

preflight() {
  [ "$(uname -s)" = Linux ] || die "this installer is for Linux."
  [ "$(uname -m)" = x86_64 ] || die "Hermes packages are built for x86_64 only."
  if [ "$(id -u)" -eq 0 ]; then
    die "run this as the user Hermes will stream for, not as root; it uses sudo where it must."
  fi
  command -v systemctl >/dev/null || die "Hermes runs as a systemd user service; systemctl was not found."
  command -v curl >/dev/null || die "curl is required."
  command -v sudo >/dev/null || die "sudo is required."
  command -v sha256sum >/dev/null || die "sha256sum is required for checked driver packages."
  if [ -e /run/ostree-booted ] || [ -e /usr/lib/ostree-booted ]; then
    die "Immutable/ostree hosts need the Hermes-KMS image-based installation; this DKMS installer is for mutable distributions."
  fi
  detect_distro
  info "Distribution: ${distro} ${distro_version}, kernel $(uname -r), user ${USER}."
  if systemctl --user is-active --quiet hermes 2>/dev/null; then
    service_was_active=1
  fi
  if [ "$DRY_RUN" = 0 ]; then
    info "sudo will ask for your password once."
    sudo -v || die "sudo is needed to install packages."
  fi
  workdir=$(mktemp -d -t hermes-install.XXXXXX)
  if [ "$distro" = ubuntu ]; then
    as_root apt-get update
  fi
}

install_hermes() {
  step "Hermes"
  local tag=latest pattern assets url file
  [ "$CHANNEL" = nightly ] && tag=nightly
  pattern=$(hermes_package_pattern)
  info "Looking for the ${CHANNEL} package in ${HERMES_REPO}..."
  # A failed lookup (offline, rate limited) is not a missing package, so it
  # never leads to the question about switching channels.
  assets=$(release_assets "$HERMES_REPO" "$tag") ||
    die "could not read the ${CHANNEL} release from GitHub; nothing was installed."
  url=$(printf '%s\n' "$assets" | grep -E "$pattern" | head -n1 || true)
  if [ -z "$url" ]; then
    if [ "$CHANNEL" = release ]; then
      warn "No stable release package for ${distro} ${distro_version}."
      if ask "Use the rolling nightly build instead (experimental)?" n; then
        assets=$(release_assets "$HERMES_REPO" nightly) || die "could not read the nightly release from GitHub."
        url=$(printf '%s\n' "$assets" | grep -E "$pattern" | head -n1 || true)
        CHANNEL=nightly
      fi
    fi
    [ -n "$url" ] || die "no Hermes package for ${distro} ${distro_version} in the releases at https://github.com/${HERMES_REPO}/releases."
  fi
  file="${workdir}/$(url_basename "$url")"
  download_verified "$url" "$file"
  install_local_package "$file"
  ok "Hermes installed."
}

install_kms() {
  step "Hermes-KMS virtual display driver"
  explain <<EOF
Hermes-KMS provides virtual displays with zero-copy capture. It is needed for
independent sessions and streaming the login screen; EVDI is an alternative for
basic streaming. The published Hermes-KMS ${KMS_RELEASE} release is the default.
You can instead build the current ${KMS_DEVELOPMENT_BRANCH} branch with DKMS.
Development changes may require a newer Hermes and can break compatibility.
EOF
  if ! ask "Install Hermes-KMS?" y; then
    keep_installed_kms_main && return 0
    if has_kms_installed; then
      kms_ready=1
      info "Using the installed Hermes-KMS module."
    fi
    return 0
  fi

  local headers assets url file from_main=0
  if ask "Build Hermes-KMS from upstream ${KMS_DEVELOPMENT_BRANCH} (experimental)?" n; then
    if ! can_install_kms_from_source "$KMS_DEVELOPMENT_BRANCH"; then
      if has_kms_installed; then kms_ready=1; fi
      notes+=("Kept the installed Hermes-KMS packages; the requested development build was skipped.")
      return 0
    fi
    from_main=1
  elif keep_installed_kms_main; then
    return 0
  fi

  headers=$(kernel_headers_package)
  case "$distro" in
    arch) pkg_install base-devel dkms "$headers" ;;
    ubuntu) pkg_install build-essential dkms "$headers" ;;
    fedora) pkg_install make gcc dkms "$headers" ;;
  esac
  if [ "$DRY_RUN" = 0 ] && [ ! -f "/lib/modules/$(uname -r)/build/Makefile" ]; then
    warn "No matching kernel headers for $(uname -r); Hermes-KMS installation skipped."
    return 0
  fi

  if [ "$from_main" = 1 ]; then
    if ! install_kms_from_source "$KMS_DEVELOPMENT_BRANCH"; then
      notes+=("The requested Hermes-KMS development build was not installed successfully.")
      return 0
    fi
  else
    assets=$(release_assets "$KMS_REPO" "$KMS_RELEASE") ||
      die "Cannot read Hermes-KMS ${KMS_RELEASE} release metadata."
    url=$(kms_package_url "$assets" core)
    if [ -n "$url" ]; then
      file="${workdir}/$(url_basename "$url")"
      download_checked_kms "$assets" "$url" "$file"
      install_local_package "$file"
    else
      warn "No matching ${KMS_RELEASE} driver package for ${distro} ${distro_version}."
      explain <<'EOF'
You can build this exact stable release tag via DKMS instead. This avoids
fetching unreviewed changes from the moving development branch.
EOF
      if ! ask "Build Hermes-KMS from its stable release tag?" n; then
        notes+=("Hermes-KMS was not installed; check the driver's release packages for your distribution.")
        return 0
      fi
      if ! install_kms_from_source "$KMS_RELEASE"; then
        notes+=("The requested Hermes-KMS release source build was not installed successfully.")
        return 0
      fi
    fi
  fi

  if ! verify_kms_installed; then
    notes+=("Hermes-KMS DKMS verification failed; do not enable independent sessions yet.")
    return 0
  fi
  did_kms=1
  kms_ready=1
  need_reboot=1

  explain <<'EOF'
EVDI remains the default Hermes virtual-display backend. Select Hermes-KMS
to enable its zero-copy path and the independent-session capabilities.
EOF
  if ask "Make Hermes-KMS Hermes' virtual display backend?" y; then
    set_config virtual_display_backend hermes_kms
  else
    notes+=("Hermes-KMS installed but not selected: set virtual_display_backend = hermes_kms in $(config_file) to use it.")
  fi
  ok "Hermes-KMS installation completed. Reboot before testing."
}

# The KWin virtual desktop does not need this private-seat helper; Gamescope does.
install_kms_broker() {
  step "Private DRM card/seat broker for Gamescope sessions"
  local assets url file rc core broker
  pkg_install acl seatd
  if [ "$distro" = fedora ] && [ "$broker_from_source" = 1 ] &&
     core=$(installed_package_version "$(kms_core_package_name)") && [ -n "$core" ]; then
    broker=$(installed_package_version "$(kms_broker_package_name)" || true)
    if [ "$broker" = "$core" ]; then
      info "Using the installed matching Hermes-KMS broker RPM."
    elif [ -n "$kms_fedora_broker_rpm" ]; then
      install_local_package "$kms_fedora_broker_rpm" || return 1
    else
      warn "A matching development broker RPM is needed. Repeat the Fedora Hermes-KMS source build to build it."
      return 1
    fi
  elif [ "$broker_from_source" = 1 ]; then
    [ -n "$kms_source_dir" ] || { warn "Missing pinned Hermes-KMS source for broker setup."; return 1; }
    as_root make -C "$kms_source_dir" install-broker-configs
    as_root systemctl daemon-reload
    as_root udevadm control --reload-rules
  else
    assets=$(release_assets "$KMS_REPO" "$KMS_RELEASE") || die "Cannot read Hermes-KMS broker release."
    url=$(kms_package_url "$assets" broker)
    if [ -z "$url" ]; then
      warn "No matching private-seat package for ${distro} ${distro_version}."
      return 1
    fi
    file="${workdir}/$(url_basename "$url")"
    download_checked_kms "$assets" "$url" "$file"
    install_local_package "$file"
  fi

  if [ "$DRY_RUN" = 0 ] && [ ! -x /usr/lib/hermes-kms/hermes-kms-setup ]; then
    warn "Missing /usr/lib/hermes-kms/hermes-kms-setup after package install."
    return 1
  fi
  info "Configuring the private-seat pool for UID $(id -u), not the root user."
  rc=0
  as_root /usr/lib/hermes-kms/hermes-kms-setup configure --user "$(id -u)" || rc=$?
  if [ "$rc" -ne 0 ] && [ "$rc" -ne 10 ]; then
    warn "Private seat setup failed (exit ${rc}). Gamescope isolation will not be enabled."
    return 1
  fi
  if [ "$rc" -eq 10 ]; then
    warn "The updated seat/card topology will be active after a reboot."
    need_reboot=1
  fi
  if ! refresh_kms_boot_image; then
    notes+=("The private device configuration is saved; refresh this kernel's boot image before rebooting.")
    return 1
  fi
  did_broker=1
  ok "Private-seat broker is configured."
  return 0
}

# Private DRM application sessions need the fork's DRM device-selection flag.
gamescope_binary() {
  local candidate
  for candidate in /usr/lib/hermes-gamescope/bin/gamescope /opt/hermes-gamescope/bin/gamescope; do
    if [ -x "$candidate" ]; then
      printf '%s\n' "$candidate"
      return 0
    fi
  done
  return 1
}

verify_gamescope_binary() {
  [ "$DRY_RUN" = 1 ] && return 0
  local binary help_text
  binary=$(gamescope_binary) || { warn "Patched Gamescope executable not found."; return 1; }
  if ! help_text=$("$binary" --help 2>&1); then
    warn "Gamescope --help failed for $binary; check its runtime dependencies."
    return 1
  fi
  if ! grep -Eq -- '--prefer-drm|--drm-device' <<<"$help_text"; then
    warn "Gamescope at $binary lacks the required private DRM override option."
    return 1
  fi
  ok "Verified Gamescope DRM option: $binary"
}

install_gamescope() {
  explain <<EOF
Isolated application sessions run the game in Gamescope, on the session's own
Hermes-KMS card and seat. Stock Gamescope can do neither: it scans out on the
GPU it renders with - your desktop's display - and reads the host's keyboard
and mouse. Hermes' build (github.com/${GAMESCOPE_REPO}, branch ${GAMESCOPE_BRANCH})
carries the patches for both. It installs beside your distribution's
Gamescope, in its own directory, so the Gamescope you already use is left
alone; Hermes looks for its own build first.
EOF
  ask "Install Hermes' Gamescope build?" y || {
    notes+=("Isolated application sessions need a Gamescope that can scan out on another device; they will refuse to start with the stock one.")
    return 0
  }

  # The fork's CI builds a package per distribution release, like Hermes'
  # own, and keeps them on a rolling release.
  local pattern assets url file src
  pattern=$(gamescope_package_pattern)
  if assets=$(release_assets "$GAMESCOPE_REPO" "$GAMESCOPE_RELEASE" 2>/dev/null) &&
    url=$(printf '%s\n' "$assets" | grep -E "$pattern" | head -n1) &&
    [ -n "$url" ]; then
    file="${workdir}/$(url_basename "$url")"
    download_verified "$url" "$file"
    install_local_package "$file"
    if ! verify_gamescope_binary; then
      notes+=("Gamescope was installed but its private DRM interface could not be verified.")
      return 0
    fi
    did_gamescope=1
    ok "Gamescope for Hermes installed in /usr/lib/hermes-gamescope."
    return 0
  fi

  if [ "$distro" = arch ]; then
    info "No prebuilt package was found; building it (a few minutes)."
    pkg_install base-devel git
    src="${workdir}/gamescope"
    run git clone --recursive --branch "$GAMESCOPE_BRANCH" "https://github.com/${GAMESCOPE_REPO}.git" "$src"
    if [ "$DRY_RUN" = 0 ]; then
      (cd "$src/packaging/hermes" && run makepkg -si --noconfirm --needed)
    else
      run makepkg -si --noconfirm --needed
    fi
    if ! verify_gamescope_binary; then
      notes+=("Gamescope was installed but its private DRM interface could not be verified.")
      return 0
    fi
    did_gamescope=1
    ok "Gamescope for Hermes installed in /usr/lib/hermes-gamescope."
    return 0
  fi

  if gamescope_unavailable; then
    warn "Isolated sessions through Gamescope are unavailable on Ubuntu 24.04 for now."
    return 0
  fi

  explain <<EOF
No package was found for ${distro} ${distro_version}; it can be built from
source into ${GAMESCOPE_SOURCE_PREFIX}, the other place Hermes looks. Gamescope
needs recent libraries, and the build may fail on an older release. The WSI
layer is left out, since it needs newer Vulkan headers than most releases ship.
EOF
  ask "Build it from source?" n || {
    notes+=("Isolated application sessions need Hermes' Gamescope; see https://github.com/${GAMESCOPE_REPO}/blob/${GAMESCOPE_BRANCH}/HERMES.md.")
    return 0
  }
  case "$distro" in
    ubuntu)
      pkg_install git meson ninja-build cmake pkg-config glslang-tools libvulkan-dev \
        libx11-dev libxmu-dev libxcomposite-dev libxrender-dev libxres-dev libxtst-dev \
        libxkbcommon-dev libdrm-dev libinput-dev libseat-dev libwayland-dev wayland-protocols \
        libxdamage-dev libxcursor-dev libxxf86vm-dev libxi-dev libpixman-1-dev libudev-dev \
        libdecor-0-dev libluajit-5.1-dev libsdl2-dev libavif-dev libcap-dev hwdata \
        libpipewire-0.3-dev libxcb-composite0-dev libxcb-res0-dev libxcb-icccm4-dev \
        libxcb-errors-dev libglm-dev xwayland libei-dev ||
        warn "Some build dependencies did not install; the build will say which are missing."
      ;;
    fedora)
      pkg_install git meson ninja-build cmake gcc-c++ glslang vulkan-headers vulkan-loader-devel \
        libX11-devel libXmu-devel libXcomposite-devel libXrender-devel libXres-devel libXtst-devel \
        libxkbcommon-devel libdrm-devel libinput-devel libseat-devel wayland-devel wayland-protocols-devel \
        libXdamage-devel libXcursor-devel libXxf86vm-devel libXi-devel pixman-devel systemd-devel \
        libdecor-devel luajit-devel SDL2-devel libavif-devel libcap-devel hwdata-devel \
        pipewire-devel xcb-util-wm-devel xcb-util-errors-devel glm-devel xorg-x11-server-Xwayland libei-devel ||
        warn "Some build dependencies did not install; the build will say which are missing."
      ;;
  esac
  local src="${workdir}/gamescope"
  run git clone --recursive --branch "$GAMESCOPE_BRANCH" "https://github.com/${GAMESCOPE_REPO}.git" "$src"
  run meson setup "$src/build" "$src" --prefix="$GAMESCOPE_SOURCE_PREFIX" --buildtype=release \
    -Dforce_fallback_for=libliftoff,vkroots,wlroots,libdisplay-info \
    -Denable_openvr_support=false -Denable_tests=false -Denable_gamescope_wsi_layer=false
  run ninja -C "$src/build"
  as_root meson install -C "$src/build" --skip-subprojects
  if ! verify_gamescope_binary; then
    notes+=("Built Gamescope, but its private DRM interface could not be verified.")
    return 0
  fi
  did_gamescope=1
  ok "Gamescope for Hermes installed in ${GAMESCOPE_SOURCE_PREFIX}."
}

# EVDI remains the default Hermes backend when Hermes-KMS is not selected.
# Do not silently install an AUR or third-party Fedora package.
has_evdi_installed() {
  [ -d /sys/module/evdi ] ||
    { command -v modinfo >/dev/null 2>&1 && modinfo evdi >/dev/null 2>&1; }
}

install_evdi_if_needed() {
  [ "$kms_ready" = 0 ] || return 0
  step "Alternative virtual display backend: EVDI"
  if has_evdi_installed; then
    ok "EVDI is already available; ordinary virtual-display streaming can use it."
    return 0
  fi
  explain <<'EOF'
Hermes-KMS was not selected, and no EVDI module was detected. Existing physical
desktop capture may still work, but virtual-display streaming needs a backend.
EVDI is the default, stable virtual-display backend; it does not support the
independent-session features offered by Hermes-KMS.
EOF
  if ! ask "Install EVDI for ordinary virtual displays?" n; then
    notes+=("No EVDI or Hermes-KMS module detected; install a virtual-display backend if needed.")
    return 0
  fi
  case "$distro" in
    arch)
      if command -v paru >/dev/null 2>&1; then
        run paru -S --needed --noconfirm evdi
      elif command -v yay >/dev/null 2>&1; then
        run yay -S --needed --noconfirm evdi
      else
        warn "An AUR helper (paru or yay) is required for the Arch evdi package."
        notes+=("Install EVDI from the AUR manually, or rerun to install Hermes-KMS.")
        return 0
      fi
      ;;
    ubuntu)
      if apt-cache show evdi-dkms >/dev/null 2>&1; then
        pkg_install evdi-dkms
      else
        warn "evdi-dkms is not available from the configured APT repositories."
        notes+=("See docs/getting_started.md for the available EVDI installation options.")
        return 0
      fi
      ;;
    fedora)
      warn "EVDI is not provided by the default Fedora repositories."
      notes+=("Use a trusted EVDI package for this Fedora kernel, or choose Hermes-KMS.")
      return 0
      ;;
  esac
  if [ "$DRY_RUN" = 0 ] && ! has_evdi_installed; then
    warn "EVDI was installed but a module for the running kernel was not found."
    notes+=("Check EVDI DKMS build logs and matching kernel headers.")
    return 0
  fi
  need_reboot=1
  ok "EVDI package installed. Reboot before using a virtual display."
}

# Hermes builds after 0.7.0 choose how an isolated session runs with the
# global isolation_method and a per-app isolation-method; 0.7.0 used a per-app
# session-type instead. The installed binary says which one it reads.
hermes_supports_isolation_method() {
  local binary
  binary=$(command -v hermes 2>/dev/null || true)
  if [ -n "$binary" ] && [ -r "$binary" ] && grep -aqF 'isolation_method' "$binary"; then
    return 0
  fi
  # A dry run has installed nothing yet: every channel installs a Hermes that
  # has it (0.8.0 and later, or a nightly).
  [ "$DRY_RUN" = 1 ]
}

kwin_virtual_entries() {
  if hermes_supports_isolation_method; then
    echo "Desktop (KWin virtual) and Steam (KWin virtual)"
  else
    echo "Detached Desktop and Detached Steam"
  fi
}

plasma_wayland_session() {
  [ "${XDG_SESSION_TYPE:-}" = wayland ] &&
    [[ "${XDG_CURRENT_DESKTOP:-}" == *KDE* || "${KDE_FULL_SESSION:-}" == true ]]
}

# Gamescope isolation needs the patched build and the private-seat broker,
# whether this run installed them or an earlier one did.
gamescope_isolation_ready() {
  [ "$did_isolated" = 1 ] && return 0
  [ -x /usr/lib/hermes-kms/hermes-kms-setup ] || return 1
  # Read-only, so it is also checked during a dry run.
  local binary help_text
  binary=$(gamescope_binary) || return 1
  help_text=$("$binary" --help 2>&1) || return 1
  grep -Eq -- '--prefer-drm|--drm-device' <<<"$help_text"
}

# Hermes' default isolation_method is gamescope: an app with a command that
# asks for a virtual display is sent to a Gamescope session, which fails to
# start without the patched Gamescope and its seat broker. Choose the method
# from what is actually installed, keeping the user's own choice wherever it
# can work.
configure_isolation_method() {
  local current
  if ! hermes_supports_isolation_method; then
    if gamescope_isolation_ready; then
      info "Hermes 0.7.0: set session-type = application on an app to run it in Gamescope."
    else
      info "Hermes 0.7.0: use the Detached entries (session-type = desktop); session-type = application needs Hermes' Gamescope."
    fi
    return 0
  fi
  current=$(config_value isolation_method)
  current=${current:-gamescope}
  if [ "$current" = gamescope ] && ! gamescope_isolation_ready; then
    explain <<'EOF'
Hermes' default isolation method is gamescope: an app with a command that asks
for a virtual display would be sent to a Gamescope session, which cannot start
without Hermes' Gamescope and the private-seat broker. kwin_virtual runs those
apps inside the KWin virtual desktop instead. Rerun this installer and choose
the Gamescope step later to switch back.
EOF
    set_config isolation_method kwin_virtual
    current=kwin_virtual
  elif [ "$current" = kwin_virtual ] && [ "$did_isolated" = 1 ]; then
    if ask "Make gamescope the isolation method for apps that ask for a virtual display?" y; then
      set_config isolation_method gamescope
      current=gamescope
    fi
  fi
  isolation_method_note=$current
  case "$current" in
    gamescope)
      info "Isolation method: gamescope. Entries without a command, and apps with isolation-method = kwin_virtual, use the KWin virtual desktop."
      ;;
    kwin_virtual)
      info "Isolation method: kwin_virtual. An app's isolation-method = gamescope selects Gamescope once it is installed."
      ;;
  esac
}

# Root services shipped with Hermes that widen Gamescope isolation. Each
# answers only the users listed in its allow file.
grant_broker_user() {
  local file=$1 tmp
  if [ -f "$file" ] && awk -v user="$USER" -v uid="$(id -u)" '
      { sub(/#.*/, ""); gsub(/^[[:space:]]+|[[:space:]]+$/, "") }
      $0 == user || $0 == uid { found = 1 }
      END { exit !found }' "$file"; then
    info "${USER} is already listed in ${file}."
    return 0
  fi
  tmp="${workdir}/${file##*/}"
  if [ -f "$file" ]; then
    cat -- "$file" >"$tmp"
  else
    : >"$tmp"
  fi
  printf '%s\n' "$USER" >>"$tmp"
  as_root install -D -m 0644 -o root -g root "$tmp" "$file"
}

system_unit_present() {
  [ "$DRY_RUN" = 1 ] || systemctl cat "$1" >/dev/null 2>&1
}

setup_optional_brokers() {
  explain <<'EOF'
Two optional root services that ship with Hermes extend Gamescope isolation.
Each answers only the users listed in its allow file under /etc/hermes.

Card broker: when the pre-configured pool of private cards is used up, it
creates another Hermes-KMS card on demand instead of refusing the launch.

Session broker: gives each paired client a Unix account of its own
(hermes-s01 upwards) with a private home under /var/lib/hermes/sessions, so a
session cannot read your files, keys or browser profiles. Games and Steam
libraries installed for your account are not visible there, and such sessions
still hear the host's audio for now. Accounts are kept until removed by hand.
The KWin virtual desktop always runs as you and does not use it.
EOF
  if ask "Enable the card broker?" n; then
    if ! system_unit_present hermes-kms-card-broker.socket; then
      warn "hermes-kms-card-broker.socket is not installed; this Hermes package has no card broker."
    elif grant_broker_user "$CARD_BROKER_ALLOW" &&
      as_root systemctl enable --now hermes-kms-card-broker.socket; then
      did_card_broker=1
      ok "Card broker enabled for ${USER}."
    else
      warn "The card broker could not be enabled; the fixed card pool still works."
    fi
  fi
  if ask "Enable the session broker (a separate Unix account per client)?" n; then
    if ! system_unit_present hermes-session-broker.socket; then
      warn "hermes-session-broker.socket is not installed; this Hermes package has no session broker."
      return 0
    fi
    # The broker refuses to create accounts until the group its polkit rule
    # confines exists; the package's sysusers entry creates it.
    if [ "$DRY_RUN" = 0 ] && ! getent group hermes-session >/dev/null 2>&1; then
      as_root systemd-sysusers || true
    fi
    if [ "$DRY_RUN" = 0 ] && ! getent group hermes-session >/dev/null 2>&1; then
      warn "The hermes-session group is missing; the session broker would refuse every account."
      return 0
    fi
    if grant_broker_user "$SESSION_BROKER_ALLOW" &&
      as_root systemctl enable --now hermes-session-broker.socket; then
      did_session_broker=1
      ok "Session broker enabled for ${USER}."
      notes+=("Session accounts (hermes-sNN) and their homes stay until removed: stop hermes-session-broker.socket, then userdel --remove the account.")
    else
      warn "The session broker could not be enabled; sessions keep running as ${USER}."
    fi
  fi
}

setup_gamescope_isolation() {
  if gamescope_unavailable; then
    warn "Ubuntu 24.04 cannot run the patched Gamescope; the KWin virtual desktop remains an option on Plasma Wayland."
    return 0
  fi
  if ! ask "Also install support for isolated Gamescope application sessions?" n; then
    info "No Gamescope or seatd changes are needed for the KWin virtual desktop."
    return 0
  fi

  explain <<'EOF'
Application isolation is a hardware-dependent experiment. It launches games
on private DRM cards and input seats, not inside the host desktop. This can
conflict with unsupported GPU drivers or other session management.
EOF
  case "$distro" in
    arch | ubuntu) pkg_install seatd pipewire pipewire-pulse wireplumber ;;
    fedora) pkg_install seatd pipewire pipewire-pulseaudio wireplumber ;;
  esac
  install_gamescope
  if [ "$did_gamescope" != 1 ]; then
    notes+=("Hermes' Gamescope is not installed; use the KWin virtual desktop until it is.")
    return 0
  fi
  if ! install_kms_broker; then
    notes+=("Private-seat broker could not be configured; Gamescope application isolation is not ready.")
    return 0
  fi
  if ! verify_gamescope_binary; then
    notes+=("Gamescope isolation is not ready: the patched Gamescope binary did not pass verification.")
    return 0
  fi

  explain <<'EOF'
An optional private /dev hides host input controllers, keyboard and audio
devices from the remote game. It needs capabilities on the Hermes binary.
Review this permission carefully: cap_sys_admin is very powerful. Packages
may reset capabilities during an upgrade.
EOF
  if ask "Allow private /dev device isolation?" n; then
    if [ "$DRY_RUN" = 0 ] && ! command -v setcap >/dev/null 2>&1; then
      warn "setcap missing; install your distribution's libcap tools first."
    else
      as_root setcap cap_sys_admin,cap_mknod,cap_sys_chroot+p /usr/bin/hermes
    fi
  fi
  did_isolated=1
  ok "Dedicated Gamescope session prerequisites configured."
  setup_optional_brokers
}

install_isolated() {
  step "Independent sessions (experimental)"
  explain <<'EOF'
Hermes can keep a remote stream apart from the host desktop in two ways:

KWIN VIRTUAL DESKTOP (KDE Plasma 6, Wayland; isolation method kwin_virtual)
  Built with help from PunkUnity's work. Your own Plasma account, files,
  settings and Steam library run on a separate virtual output; the physical
  desktop stays usable and its keyboard/mouse do not control the remote view.
  It does NOT need a patched Gamescope or a private-seat broker.

GAMESCOPE (private DRM card and seat; isolation method gamescope)
  A game runs in its own patched Gamescope on a dedicated Hermes-KMS DRM card
  and input seat, with separate PipeWire audio and optional private devices.
  This needs a private-seat broker, seatd and Hermes' Gamescope build.

Both are experimental. Shared-host streams (the usual Desktop and apps) stay
available beside them. Future releases may change these modes.
EOF
  if [ "$kms_ready" = 0 ]; then
    warn "Skipping independent sessions: a working Hermes-KMS driver is required."
    return 0
  fi
  if ! ask "Enable independent sessions?" n; then
    return 0
  fi
  if ! plasma_wayland_session; then
    warn "The KWin virtual desktop needs an active KDE Plasma 6 Wayland desktop."
    warn "Elsewhere, use Gamescope isolation, or hermes_kms_session_compositor = weston (which needs the private-seat broker)."
  fi

  set_config virtual_display_backend hermes_kms
  set_config hermes_kms_isolated_sessions enabled
  if [ "$DRY_RUN" = 1 ] || [ -x /usr/bin/hermes-detached-session ]; then
    did_kwin_virtual=1
    ok "Independent-session capability enabled; shared streaming remains available."
  else
    warn "The KWin virtual desktop helper is absent; check the Hermes package's KWin build."
    notes+=("The KWin virtual desktop requires /usr/bin/hermes-detached-session and KDE Plasma 6 Wayland.")
  fi
  info "App list entries for the KWin virtual desktop: $(kwin_virtual_entries)."

  setup_gamescope_isolation
  configure_isolation_method
}

# The login greeter uses the seat0 host card. The broker's private cards and
# their ACLs do not give Hermes access to that host before login.
configure_prelogin_render_access() {
  local account group=hermes-kms-prelogin entry group_name password gid members rule staged verification
  local node device role access_uid
  local -a host_nodes=()
  account=$(id -un) || return 1
  rule=/etc/udev/rules.d/99-hermes-kms-prelogin-access.rules
  staged="${workdir}/${rule##*/}"
  cat >"$staged" <<'EOF' || return 1
# Managed by the Hermes installer for read-only pre-login capture.
ACTION=="add|change", SUBSYSTEM=="drm", KERNEL=="renderD[0-9]*", DEVPATH=="*/platform/hermes-kms*/drm/renderD*", ATTRS{hermes_kms_role}=="host", ATTRS{hermes_kms_access_uid}=="", GROUP:="hermes-kms-prelogin", MODE:="0640"
ACTION=="add|change", SUBSYSTEM=="drm", KERNEL=="renderD[0-9]*", DEVPATH=="*/platform/hermes-kms/drm/renderD*", ATTRS{hermes_kms_role}=="general", ATTRS{hermes_kms_access_uid}=="", GROUP:="hermes-kms-prelogin", MODE:="0640"
EOF
  if [ "$DRY_RUN" = 1 ]; then
    info "Dry-run: would grant read-only access to the Hermes-KMS host render node through the ${group} system group."
    return 0
  fi
  for node in /sys/class/drm/renderD*; do
    [ -e "$node" ] || continue
    device=$(readlink -f "$node/device") || continue
    case "$device" in /sys/devices/platform/hermes-kms*) ;; *) continue ;; esac
    role=$(cat "$device/hermes_kms_role" 2>/dev/null) || continue
    access_uid=$(cat "$device/hermes_kms_access_uid" 2>/dev/null) || continue
    [ -z "$access_uid" ] || continue
    if [ "$role" = host ] || { [ "$role" = general ] && [ "${device##*/}" = hermes-kms ]; }; then
      host_nodes+=("$node")
    fi
  done
  if [ "$MODE" = prelogin-access ] && [ "${#host_nodes[@]}" -eq 0 ]; then
    warn "No Hermes-KMS host render node was found. Load Hermes-KMS with a host card on seat0."
    return 1
  fi
  if [ -L "$rule" ] || { [ -e "$rule" ] && ! cmp -s -- "$staged" "$rule"; }; then
    warn "Keeping your existing $rule. Review it for read-only pre-login access."
    return 1
  fi
  if ! entry=$(getent group "$group"); then
    as_root groupadd --system "$group" || return 1
    entry=$(getent group "$group") || return 1
  fi
  IFS=: read -r group_name password gid members <<<"$entry"
  if [ "$group_name" != "$group" ] || ! [[ "$gid" =~ ^[1-9][0-9]*$ ]] ||
     { [ -n "$members" ] && [ "$members" != "$account" ]; } ||
     ! getent passwd | awk -F: -v gid="$gid" '$4 == gid {found=1} END {exit found}'; then
    warn "Existing group ${group} is not dedicated to ${account}; no device access was granted."
    return 1
  fi
  if udevadm --help 2>/dev/null | grep -q 'verify'; then
    if ! verification=$(udevadm verify "$staged" 2>&1) ||
       grep -Eqi 'not a system group|deprecated' <<<"$verification"; then
      warn "Could not validate the Hermes-KMS host access rule: $verification"
      return 1
    fi
  fi
  if [ -z "$members" ]; then
    as_root usermod -aG "$group" "$account" || return 1
  fi
  if [ ! -e "$rule" ]; then
    as_root install -Dm644 "$staged" "$rule" || return 1
  fi
  as_root udevadm control --reload-rules || return 1
  for node in "${host_nodes[@]}"; do
    as_root udevadm trigger --action=change --settle "$node" || return 1
  done
  info "Hermes-KMS pre-login access is limited to the host render node. Reboot for the user manager to inherit the new group."
}

# Fedora can load Hermes-KMS from the initramfs before it sees new modprobe
# settings on disk. Refresh only the running kernel's affected image.
refresh_kms_boot_image() {
  [ "$distro" = fedora ] || return 0
  if [ "$DRY_RUN" = 1 ]; then
    info "Dry-run: would refresh this Fedora kernel's initramfs if it contains Hermes-KMS with stale options."
    return 0
  fi
  local kernel
  kernel=$(uname -r)
  refresh_fedora_kms_image "$kernel" "/boot/initramfs-${kernel}.img" /etc/modprobe.d/hermes-kms.conf
}

refresh_fedora_kms_image() {
  local kernel=$1 image=$2 options=$3 inventory image_options disk_options
  local staging replacement result=1
  [ -f "$options" ] && [ -f "$image" ] || return 0
  disk_options=$(cat "$options") || return 1
  if ! inventory=$(sudo lsinitrd "$image"); then
    warn "Could not inspect $image for stale Hermes-KMS options."
    return 1
  fi
  grep -Eq '/hermes_kms[.]ko([.][[:alnum:]]+)?$' <<<"$inventory" || return 0
  image_options=$(sudo lsinitrd -f "$options" "$image" 2>/dev/null || true)
  [ "$image_options" != "$disk_options" ] || return 0
  if ! staging=$(sudo mktemp -d -- "${image%/*}/.hermes-kms-initramfs.XXXXXXXX"); then
    warn "Could not stage a replacement for $image."
    return 1
  fi
  replacement="$staging/${image##*/}"
  if as_root dracut --force "$replacement" "$kernel" &&
     image_options=$(sudo lsinitrd -f "$options" "$replacement") &&
     [ "$image_options" = "$disk_options" ] &&
     inventory=$(sudo lsinitrd "$replacement") &&
     grep -Eq '/hermes_kms[.]ko([.][[:alnum:]]+)?$' <<<"$inventory" &&
     as_root chmod --reference="$image" "$replacement" &&
     as_root chown --reference="$image" "$replacement" &&
     { ! command -v selinuxenabled >/dev/null 2>&1 || ! selinuxenabled || as_root chcon --reference="$image" "$replacement"; } &&
     as_root mv -fT -- "$replacement" "$image"; then
    result=0
  fi
  as_root rm -rf -- "$staging" || warn "Could not remove the temporary boot-image directory $staging."
  if [ "$result" != 0 ]; then
    warn "Could not verify and install the refreshed Hermes-KMS boot image. Keeping $image."
    return 1
  fi
  ok "Updated the Hermes-KMS options in $image."
  need_reboot=1
}

prelogin_unit_enabled() {
  systemctl --user is-enabled --quiet hermes.service 2>/dev/null &&
    systemctl --user cat hermes.service 2>/dev/null | grep -Fxq 'WantedBy=default.target' &&
    [ "$(loginctl show-user "$(id -u)" -p Linger --value 2>/dev/null)" = yes ]
}

setup_prelogin() {
  step "Streaming the login screen (experimental)"
  explain <<'EOF'
Normally Hermes starts when you log in, so after a reboot nothing can connect
until someone logs in at the machine. With this, Hermes starts at boot and
streams the login screen: the client types the password and the stream carries
on into the desktop. It has been run on KDE Plasma with SDDM, Hermes-KMS and an
AMD GPU. It needs Hermes-KMS, your user in the input group, and a greeter that
lights a new display by itself (SDDM's Wayland greeter).
EOF
  if [ "$kms_ready" = 0 ]; then
    info "Skipped: streaming the login screen needs Hermes-KMS."
    return 0
  fi
  ask "Set up streaming the login screen?" n || return 0

  if [ "$DRY_RUN" = 0 ] && ! hermes --help 2>&1 | grep -- '--prelogin' >/dev/null; then
    warn "This Hermes build has no --prelogin command; install a newer one first."
    return 0
  fi
  local signing_problem account
  if signing_problem=$(kms_secure_boot_problem); then
    warn "$signing_problem"
    notes+=("Pre-login startup was not enabled. Resolve module signing, then rerun pre-login setup.")
    return 0
  fi
  if ! configure_prelogin_render_access || ! refresh_kms_boot_image; then
    notes+=("Pre-login startup was not enabled. Finish the Hermes-KMS setup shown above and retry.")
    return 0
  fi
  if [ "$(config_value virtual_display_backend)" != hermes_kms ]; then
    info "Selecting Hermes-KMS for the requested pre-login streaming setup."
    set_config virtual_display_backend hermes_kms || return 1
  fi
  account=$(id -un)
  if ! id -nG "$account" | tr ' ' '\n' | grep -Fxq input; then
    as_root usermod -aG input "$account" || return 1
  fi

  if systemctl is-enabled --quiet sddm 2>/dev/null; then
    explain <<'EOF'
SDDM is your display manager. Its X11 greeter never lights a virtual display,
so the login screen would be black. Hermes can add a drop-in that switches SDDM
to its Wayland greeter, /etc/sddm.conf.d/10-hermes-wayland.conf.
EOF
    if grep -Eqs '^[[:space:]]*DisplayServer[[:space:]]*=[[:space:]]*x11' /etc/sddm.conf; then
      warn "/etc/sddm.conf sets DisplayServer=x11, which overrides drop-ins; change it there."
    fi
    if grep -Eqs '^[[:space:]]*User[[:space:]]*=[[:space:]]*[^[:space:]]' /etc/sddm.conf /etc/sddm.conf.d/*.conf; then
      warn "SDDM has autologin set up; with autologin there is no login screen to stream."
    fi
    if ask "Switch SDDM to its Wayland greeter?" y; then
      local dropin="${workdir}/10-hermes-wayland.conf"
      cat >"$dropin" <<'EOF'
# Written by Hermes' installer: the Wayland greeter lights a virtual display
# by itself, so Hermes can stream the login screen. Remove this file to go
# back to SDDM's defaults.
[General]
DisplayServer=wayland
GreeterEnvironment=QT_WAYLAND_SHELL_INTEGRATION=layer-shell

[Wayland]
CompositorCommand=kwin_wayland --drm --no-lockscreen --no-global-shortcuts --locale1
EOF
      as_root install -Dm644 "$dropin" /etc/sddm.conf.d/10-hermes-wayland.conf
    fi
  fi
  # The CLI returns 1 both for a successful enable with missing readiness
  # checks and for an enable failure. Check the resulting unit before claiming
  # success; a group change or a fresh module can still need a reboot.
  if ! run hermes --prelogin enable && ! prelogin_unit_enabled; then
    notes+=("Hermes did not enable pre-login startup; inspect 'hermes --prelogin status'.")
    return 0
  fi
  need_reboot=1
  did_prelogin=1
  ok "Hermes is configured to start at boot. Reboot, then run 'hermes --prelogin status' and test from a paired client at the login screen."
}

enable_service() {
  step "Hermes service"
  run systemctl --user daemon-reload
  if run systemctl --user enable --now hermes; then
    ok "hermes.service is enabled."
  else
    warn "Could not start hermes.service now; check systemctl --user status hermes."
    return 0
  fi
  if [ "$service_was_active" = 1 ] && [ "$DRY_RUN" = 0 ]; then
    explain <<'EOF'
Hermes was running before installation. The package or configuration may
have changed. Restarting Hermes disconnects active streams.
EOF
    if ask "Restart the existing Hermes service to apply changes?" n; then
      if run systemctl --user restart hermes; then
        ok "Hermes restarted with the installed binary and configuration."
      else
        warn "Hermes failed to restart; inspect systemctl --user status hermes."
      fi
    else
      notes+=("Hermes was active and was not restarted; restart it manually when no clients are connected.")
    fi
  fi
}


# True when isolated sessions are on and the effective isolation method is
# Gamescope, but nothing installed can start a Gamescope session.
isolation_method_broken() {
  config_flag_enabled hermes_kms_isolated_sessions || return 1
  hermes_supports_isolation_method || return 1
  local method
  method=$(config_value isolation_method)
  [ "${method:-gamescope}" = gamescope ] || return 1
  ! gamescope_isolation_ready
}

check_isolation_method() {
  config_flag_enabled hermes_kms_isolated_sessions || return 0
  hermes_supports_isolation_method || return 0
  if isolation_method_broken; then
    warn "isolation_method is gamescope, but Hermes' Gamescope or its seat broker is not ready."
    warn "Launches that ask for a virtual display will fail; set isolation_method = kwin_virtual in $(config_file)."
  else
    local method
    method=$(config_value isolation_method)
    ok "Isolation method: ${method:-gamescope}."
  fi
}

post_install_checks() {
  step "Post-install checks"
  if [ "$DRY_RUN" = 1 ]; then
    info "Dry run only: no packages, services or configuration were changed."
    return 0
  fi
  if command -v hermes >/dev/null 2>&1; then
    ok "Hermes executable found in PATH."
  else
    warn "Hermes executable missing from PATH."
  fi
  if systemctl --user is-active --quiet hermes 2>/dev/null; then
    ok "Hermes user service is active."
  else
    warn "Service not active: run systemctl --user status hermes."
  fi
  if [ "$kms_ready" = 1 ]; then
    verify_kms_installed || true
    kms_runtime_diagnostics
  fi
  if [ "$did_gamescope" = 1 ]; then
    verify_gamescope_binary || true
  fi
  if [ "$did_kwin_virtual" = 1 ] && [ ! -x /usr/bin/hermes-detached-session ]; then
    warn "The KWin virtual desktop helper (hermes-detached-session) is missing."
  fi
  check_isolation_method
  for input_node in /dev/uinput /dev/uhid; do
    if [ ! -c "$input_node" ]; then
      warn "$input_node is missing; virtual input may need kernel/udev setup."
    elif [ ! -r "$input_node" ] || [ ! -w "$input_node" ]; then
      warn "$input_node is not readable/writable by this user; check input udev rules and ACLs."
    fi
  done
  info "Package checks cannot verify real GPU capture, input or private sessions."
  info "After a reboot, use the Hermes Audio/Video diagnostics and test a stream."
}

summary() {
  step "Done"
  if [ "$DRY_RUN" = 1 ]; then
    info "Dry-run completed; no packages or configuration were changed."
    return 0
  fi
  if [ "$MODE" = update ]; then
    info "Update summary (1=updated; 0=unchanged/skipped): Hermes=$updated_hermes KMS=$updated_kms Gamescope=$updated_gamescope EVDI=$updated_evdi"
  fi
  info "Web UI: https://localhost:47990 (create a username and password on first visit)."
  [ "$kms_ready" = 1 ] && info "Hermes-KMS: DKMS installed for this kernel."
  [ "$did_kwin_virtual" = 1 ] && info "KWin virtual desktop: enabled (needs KDE Plasma 6 Wayland)."
  [ "$did_broker" = 1 ] && info "Private-seat brokers: configured."
  [ "$did_isolated" = 1 ] && info "Gamescope application isolation: configured."
  [ -n "$isolation_method_note" ] && info "Isolation method: ${isolation_method_note}."
  [ "$did_card_broker" = 1 ] && info "Card broker: enabled."
  [ "$did_session_broker" = 1 ] && info "Session broker: enabled (one Unix account per client)."
  [ "$did_gamescope" = 1 ] && info "Gamescope for Hermes: installed."
  [ "$did_prelogin" = 1 ] && info "Login screen streaming: configured; verify readiness after reboot."
  local note
  for note in ${notes[@]+"${notes[@]}"}; do
    warn "$note"
  done
  if [ "$need_reboot" = 1 ]; then
    printf '\n    %sReboot before testing the new driver or private DRM seats.%s\n' "$bold" "$reset"
  fi
}

# Update mode only touches components already installed. It never changes the
# current virtual display backend, enables experimental modes or reconfigures
# pre-login streaming as part of a package update.
install_local_update_package() {
  case "$distro" in
    arch) as_root pacman -U --noconfirm "$@" ;;
    ubuntu) as_root apt-get install --reinstall -y "$@" ;;
    fedora) as_root dnf reinstall -y "$@" ;;
  esac
}

update_hermes() {
  step "Update Hermes host"
  local installed tag=latest pattern assets url candidate relation file digest
  installed=$(installed_package_version "$(hermes_package_name)" || true)
  [ -n "$installed" ] ||
    die "--update requires a package-managed Hermes installation; run without --update for initial setup."
  [ "$CHANNEL" = nightly ] && tag=nightly
  pattern=$(hermes_package_pattern)
  assets=$(release_assets "$HERMES_REPO" "$tag") ||
    die "Cannot fetch Hermes $CHANNEL release metadata; installed package was preserved."
  url=$(release_asset_url "$assets" "$pattern")
  [ -n "$url" ] ||
    die "No $CHANNEL package for $distro $distro_version; leaving Hermes $installed installed."
  candidate=$(hermes_asset_version "$url") || die "Could not parse candidate Hermes version."
  relation=$(candidate_relation "$installed" "$candidate")
  info "Installed Hermes $installed; selected $CHANNEL candidate $candidate."
  if [ "$relation" = same ] && [ "$CHANNEL" = release ]; then
    ok "Already on the latest stable Hermes package."
    return 0
  fi
  if [ "$relation" = older ]; then
    warn "The selected $CHANNEL build is older than the installed package."
    ask "Explicitly downgrade Hermes $installed to $candidate?" n || return 0
  else
    ask "Update Hermes to $candidate ($CHANNEL)?" y || return 0
  fi
  file="${workdir}/$(url_basename "$url")"
  download_verified "$url" "$file"
  if [ "$DRY_RUN" = 1 ]; then
    info "Dry-run: would inspect the asset and update Hermes if needed."
    return 0
  fi
  digest=$(sha256sum "$file")
  digest=${digest%% *}
  if [ "$relation" = same ] && cached_asset_matches "hermes-$CHANNEL" "$digest"; then
    ok "Hermes $CHANNEL artifact unchanged; no reinstall needed."
    return 0
  fi
  backup_config_for_update
  if [ "$relation" = same ]; then
    install_local_update_package "$file"
  else
    install_local_package "$file"
  fi
  updated_hermes=1
  remember_asset "hermes-$CHANNEL" "$digest"
  ok "Hermes updated. Existing user configuration was preserved."
}

# No KMS package is added during updates. A pinned 0.4.1 is never used to
# downgrade a newer driver just because Hermes itself was updated.
update_kms() {
  step "Update existing Hermes-KMS"
  keep_installed_kms_main && return 0
  local current core_version relation headers assets url broker_url
  local core_file broker_file broker_version native_version src
  current=$(kms_installed_version || true)
  if [ -z "$current" ]; then
    info "Hermes-KMS is not installed; skipping optional driver."
    return 0
  fi
  core_version=$(kms_base_version "$current")
  relation=$(candidate_relation "$core_version" "${KMS_RELEASE#v}")
  if [ "$relation" = older ]; then
    warn "Hermes-KMS $current is newer than pinned ${KMS_RELEASE#v}; not downgrading."
    return 0
  fi
  if [ "$relation" = same ]; then
    if has_kms_installed; then
      kms_ready=1
      ok "Hermes-KMS $current is already installed for this kernel."
      return 0
    fi
    warn "Hermes-KMS exists, but its DKMS build is missing for $(uname -r)."
    if ! ask "Repair the installed Hermes-KMS DKMS build for this kernel?" n; then
      notes+=("Hermes-KMS is registered but not installed for $(uname -r).")
      return 0
    fi
    pkg_install "$(kernel_headers_package)"
    if [ "$DRY_RUN" = 1 ]; then
      info "Dry-run: would rebuild and install the registered Hermes-KMS DKMS module."
      return 0
    fi
    if [ ! -f "/lib/modules/$(uname -r)/build/Makefile" ]; then
      warn "Missing exact kernel headers; cannot repair DKMS."
      return 0
    fi
    local registered
    registered=$(dkms status -m hermes-kms 2>/dev/null |
      awk -F '[/,:]' '$1 == "hermes-kms" && $2 != "" { print $2; exit }')
    if [ -z "$registered" ]; then
      warn "No registered DKMS source version; cannot repair without a source package."
      return 0
    fi
    if ! as_root dkms build -m hermes-kms -v "$registered" -k "$(uname -r)" ||
       ! as_root dkms install -m hermes-kms -v "$registered" -k "$(uname -r)"; then
      warn "DKMS repair failed; check the build log and matching kernel headers."
      return 0
    fi
    if verify_kms_installed; then
      kms_ready=1
      updated_kms=1
      need_reboot=1
      ok "Hermes-KMS repaired. Reboot before testing the driver."
    fi
    return 0
  fi
  ask "Update installed Hermes-KMS $current to ${KMS_RELEASE#v}?" y || return 0
  native_version=$(installed_package_version "$(kms_core_package_name)" || true)
  broker_version=$(installed_package_version "$(kms_broker_package_name)" || true)
  headers=$(kernel_headers_package)
  assets=$(release_assets "$KMS_REPO" "$KMS_RELEASE") ||
    die "Cannot fetch pinned Hermes-KMS release metadata; old driver remains."
  url=$(kms_package_url "$assets" core)
  if [ -z "$url" ] && [ -n "$native_version" ]; then
    warn "No matching native KMS package. Refusing to overwrite a package-managed driver with a source install."
    return 0
  fi
  if [ -z "$url" ]; then
    warn "No matching native Hermes-KMS package for this distribution."
    ask "Replace the existing source-installed DKMS driver from pinned tag?" n || return 0
  fi
  if [ "$distro" = arch ]; then pkg_install base-devel dkms "$headers"
  elif [ "$distro" = ubuntu ]; then pkg_install build-essential dkms "$headers"
  else pkg_install make gcc dkms "$headers"; fi
  if [ "$DRY_RUN" = 0 ] && [ ! -f "/lib/modules/$(uname -r)/build/Makefile" ]; then
    warn "Matching headers for $(uname -r) unavailable; not replacing driver."
    return 0
  fi
  if [ -n "$url" ]; then
    broker_url=''
    if [ -n "$broker_version" ]; then
      broker_url=$(kms_package_url "$assets" broker)
      if [ -z "$broker_url" ]; then
        warn "Broker package for this OS missing; cannot safely update just the core."
        return 0
      fi
    fi
    core_file="${workdir}/$(url_basename "$url")"
    download_checked_kms "$assets" "$url" "$core_file"
    if [ -n "$broker_url" ]; then
      broker_file="${workdir}/$(url_basename "$broker_url")"
      download_checked_kms "$assets" "$broker_url" "$broker_file"
      install_local_package "$core_file" "$broker_file"
      did_broker=1
    else
      install_local_package "$core_file"
    fi
  else
    pkg_install git
    src="$workdir/Hermes-KMS"
    run git clone --depth 1 --branch "$KMS_RELEASE" "https://github.com/${KMS_REPO}.git" "$src"
    as_root make -C "$src" dkms-install
    if [ -x /usr/lib/hermes-kms/hermes-kms-setup ]; then
      as_root make -C "$src" install-broker-configs
    fi
  fi
  if [ "$DRY_RUN" = 1 ]; then
    info "Dry-run: planned Hermes-KMS upgrade; no package or driver was changed."
    return 0
  fi
  if verify_kms_installed; then
    kms_ready=1
    updated_kms=1
    need_reboot=1
    ok "Hermes-KMS updated; reboot before testing the module."
  else
    notes+=("Hermes-KMS update incomplete; inspect dkms status and kernel headers.")
  fi
}

update_gamescope() {
  step "Update existing Hermes Gamescope"
  local installed binary pattern assets url file digest candidate relation
  installed=$(installed_package_version "$(gamescope_package_name)" || true)
  binary=$(gamescope_binary || true)
  if [ -z "$installed" ] && [ -z "$binary" ]; then
    info "Patched Gamescope is not installed; skipping optional component."
    return 0
  fi
  if [ -z "$installed" ]; then
    warn "The Gamescope installation is source-built rather than package-managed."
    if ask "Rebuild/migrate the existing Gamescope to the current Hermes fork?" n; then
      install_gamescope
      [ "$did_gamescope" = 1 ] && updated_gamescope=1
    fi
    return 0
  fi
  pattern=$(gamescope_package_pattern)
  if ! assets=$(release_assets "$GAMESCOPE_REPO" "$GAMESCOPE_RELEASE"); then
    warn "Gamescope release unavailable. Existing package left intact."
    return 0
  fi
  url=$(release_asset_url "$assets" "$pattern")
  if [ -z "$url" ]; then
    warn "No matching patched Gamescope asset for $distro $distro_version."
    return 0
  fi
  candidate=$(gamescope_asset_version "$url") || {
    warn "Could not parse Gamescope package version. Update skipped."
    return 0
  }
  relation=$(candidate_relation "$installed" "$candidate")
  if [ "$relation" = older ]; then
    warn "The rolling Gamescope asset ($candidate) is older than installed $installed."
    ask "Explicitly downgrade Gamescope?" n || return 0
  else
    ask "Check/update patched Gamescope ($installed -> $candidate)?" y || return 0
  fi
  file="${workdir}/$(url_basename "$url")"
  download_verified "$url" "$file"
  if [ "$DRY_RUN" = 1 ]; then
    info "Dry-run: would compare Gamescope asset checksum."
    return 0
  fi
  digest=$(sha256sum "$file")
  digest=${digest%% *}
  if cached_asset_matches gamescope "$digest" && verify_gamescope_binary; then
    did_gamescope=1
    ok "Gamescope rolling artifact unchanged and the patched binary is usable."
    return 0
  fi
  if [ "$relation" = same ]; then
    install_local_update_package "$file"
  else
    install_local_package "$file"
  fi
  if verify_gamescope_binary; then
    did_gamescope=1
    updated_gamescope=1
    remember_asset gamescope "$digest"
    ok "Hermes Gamescope updated."
  else
    notes+=("Gamescope was updated, but the patched DRM interface could not be verified.")
  fi
}

update_evdi() {
  local package
  case "$distro" in
    arch) package=evdi ;;
    ubuntu) package=evdi-dkms ;;
    fedora) return 0 ;;
  esac
  [ -n "$(installed_package_version "$package" || true)" ] || return 0
  step "Optional EVDI update"
  ask "Update the already installed EVDI package?" n || return 0
  if [ "$distro" = ubuntu ]; then
    pkg_install evdi-dkms
  elif command -v paru >/dev/null 2>&1; then
    run paru -S --noconfirm evdi
  elif command -v yay >/dev/null 2>&1; then
    run yay -S --noconfirm evdi
  else
    warn "Cannot update AUR EVDI without a configured AUR helper."
    return 0
  fi
  if [ "$DRY_RUN" = 0 ]; then
    updated_evdi=1
    need_reboot=1
  fi
}

finish_update_service() {
  [ "$updated_hermes" = 1 ] || return 0
  step "Hermes service after update"
  if [ "$service_was_active" = 0 ]; then
    info "Hermes was stopped; preserving its stopped/disabled state."
    return 0
  fi
  explain <<'EOF'
Hermes was updated but is still running its old executable.
Restarting disconnects clients, so it requires confirmation.
EOF
  if ask "Restart the existing Hermes service now?" n; then
    run systemctl --user daemon-reload
    if run systemctl --user restart hermes; then
      ok "Hermes restarted with the new executable."
    else
      warn "Hermes service could not be restarted; check its status."
    fi
  else
    notes+=("Hermes was updated but not restarted; restart it when no sessions are active.")
  fi
}

# Builds after 0.7.0 default isolation_method to gamescope and route apps that
# ask for a virtual display through it. A host that enabled isolated sessions
# for the Detached desktop alone would see those launches fail after the
# update, so the updater points that out and offers the KWin method. It only
# changes the setting with consent; --yes leaves it alone.
update_isolation_method() {
  isolation_method_broken || return 0
  step "Isolation method after update"
  explain <<'EOF'
This Hermes build chooses how isolated sessions run with isolation_method,
which defaults to gamescope: apps with a command that ask for a virtual display
start in a Gamescope session. Hermes' Gamescope or its seat broker is not
ready here, so those launches would fail. kwin_virtual runs them inside the
KWin virtual desktop instead.
EOF
  if ask "Set isolation_method = kwin_virtual?" n; then
    set_config isolation_method kwin_virtual
    isolation_method_note=kwin_virtual
  else
    notes+=("isolation_method defaults to gamescope, which is not ready here; set isolation_method = kwin_virtual or install Hermes' Gamescope.")
  fi
}

run_updater() {
  update_hermes
  update_kms
  update_gamescope
  update_evdi
  update_isolation_method
  finish_update_service
  post_install_checks
  summary
}

main() {
  while [ "$#" -gt 0 ]; do
    case "$1" in
      --update | --upgrade) MODE=update ;;
      --prelogin-access) MODE=prelogin-access ;;
      --nightly) CHANNEL=nightly ;;
      --yes | -y) ASSUME_YES=1 ;;
      --dry-run) DRY_RUN=1 ;;
      -h | --help)
        usage
        exit 0
        ;;
      *)
        usage >&2
        exit 2
        ;;
    esac
    shift
  done

  printf '%sHermes installer / updater%s\n' "$bold" "$reset"
  [ "$DRY_RUN" = 1 ] && warn "Dry run: commands are shown, not run."
  if [ "$MODE" = prelogin-access ]; then
    [ "$(uname -s)" = Linux ] || die "this setup is for Linux."
    [ "$(id -u)" -ne 0 ] || die "run this as the Hermes account. The script uses sudo to install the host access rule."
    if [ "$DRY_RUN" = 0 ]; then
      command -v sudo >/dev/null || die "sudo is required."
      command -v udevadm >/dev/null || die "udevadm is required."
    fi
    workdir=$(mktemp -d -t hermes-install.XXXXXX)
    configure_prelogin_render_access || die "could not configure Hermes-KMS host render access."
    return 0
  fi
  preflight
  if [ "$MODE" = update ]; then
    run_updater
    return 0
  fi
  install_hermes
  install_kms
  install_evdi_if_needed
  install_isolated
  setup_prelogin
  enable_service
  post_install_checks
  summary
}

main "$@"
