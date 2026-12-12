#!/usr/bin/env bash
# Interactive Linux source builder. Keep the terminal open for compiler progress.
set -euo pipefail
builder="$(dirname "$0")/from_game.py"
if (( $# )); then
    exec python3 -u "$builder" "$@"
fi
choose_directory() {
    zenity --file-selection --directory --title="$1"
}
game="$(choose_directory 'EutherPort • StarCraft II Wings of Liberty 1.0 (enUS)')"
PS4_STACK="${PS4_STACK:-$(choose_directory 'EutherPort • OpenGNM stack')}"
EUTHERPORT_ROOT="${EUTHERPORT_ROOT:-$(choose_directory 'EutherPort • OrbisRecompProvisioner')}"
export PS4_STACK EUTHERPORT_ROOT
options=()
if zenity --question --title=EutherPort --text='Include skirmish maps (Simple64, Simple96, Simple128 and Flat64)?' \
        --ok-label='Select maps' --cancel-label='Campaign and co-op only'; then
    options+=(--maps "$(choose_directory 'EutherPort • Maps/Melee')")
fi
exec python3 -u "$builder" "$game" "${options[@]}"
