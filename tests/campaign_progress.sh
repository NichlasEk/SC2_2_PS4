#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/Users/Player/Documents/StarCraft II/Banks"
bank="$tmp/Users/Player/Documents/StarCraft II/Banks/TCampaign.SC2Bank"
cat >"$bank" <<'XML'
<Bank>
    <Section name="MissionCompletedAge">
        <Key name="4">
            <Value int="2"/>
        </Key>
    </Section>
    <Section name="MissionAvailableAge">
        <Key name="4">
            <Value int="1"/>
        </Key>
        <Key name="17">
            <Value int="2"/>
        </Key>
        <Key name="5">
            <Value int="0"/>
        </Key>
    </Section>
    <Section name="Unrelated">
        <Key name="2">
            <Value int="1"/>
        </Key>
    </Section>
</Bank>
XML
cp "$bank" "$tmp/original"
${CC:-cc} -std=c11 -Wall -Werror -Ihal -Iruntime runtime/progress.c -x c - -o "$tmp/check" <<'C'
#include "progress.h"
#include <assert.h>
int main(int argc, char **argv) {
    const char *root = argv[1];
    const int missions[] = {2, 4, 5, 6};
    CampaignProgress p = campaign_load(root);
    assert(!p.last && p.completed == (1u << 4));
    assert(p.available == ((1u << 4) | (1u << 5)));
    assert(campaign_continue(p, missions, 4) == 5);
    assert(!campaign_continue(p, missions, 2));
    assert(!campaign_bookmark(root, 0) && !campaign_bookmark(root, 30));
    assert(campaign_bookmark(root, 2));
    assert(campaign_continue(campaign_load(root), missions, 4) == 2);
    assert(campaign_bookmark(root, 4));
    assert(campaign_continue(campaign_load(root), missions, 4) == 5);
    return 0;
}
C
"$tmp/check" "$tmp"
cmp "$bank" "$tmp/original"
echo "Campaign branches, bookmark, availability and bank preservation OK"
