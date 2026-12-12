#!/usr/bin/env bash
# Draw EutherPort's orbital beacon from geometric primitives.
set -euo pipefail
cd "$(dirname "$0")"
function draw_background() {
cat <<'SVG'
<defs>
 <radialGradient id="sky" cx="30%" cy="80%" r="94%">
 <stop stop-color="#155465"/><stop offset=".55" stop-color="#0a203c"/><stop offset="1" stop-color="#040916"/>
 </radialGradient>
 <linearGradient id="ice" x2="0" y2="1">
 <stop stop-color="#efffff"/><stop offset="1" stop-color="#26e7ca"/>
 </linearGradient>
</defs>
<rect width="100%" height="100%" fill="url(#sky)"/>
SVG
awk -v w="$1" -v h="$2" 'BEGIN{n=763;for(i=0;i<w/2;i++){n=n*48271%2147483647;x=n%w;n=n*48271%2147483647;printf "<circle cx=\"%d\" cy=\"%d\" r=\"%.1f\" fill=\"#c6faff\" opacity=\"%.1f\"/>\n",x,n%h,0.5+(n%10)/10,0.2+(n%7)/10}}'
}
{
echo '<svg xmlns="http://www.w3.org/2000/svg" width="512" height="512">'
draw_background 512 512
cat <<'SVG'
<g fill="none" stroke="#52dbec" transform="rotate(-32 256 256)">
 <circle cx="256" cy="256" r="189" stroke-width="2" opacity=".42"/>
 <circle cx="256" cy="256" r="199" stroke-width="6" stroke-dasharray="2 11" opacity=".45"/>
 <path d="M67 256a189 189 0 0 1 378 0" stroke-width="8"/>
 <circle cx="445" cy="256" r="16" stroke="#083047" stroke-width="6" fill="#ffb452"/>
</g>
<path transform="skewX(-12) translate(54 0)" fill="url(#ice)" d="M151 142H371L340 193H151Z M151 230H326L295 281H151Z M151 318H371L340 369H151Z"/>
</svg>
SVG
} | rsvg-convert | magick png:- -strip -depth 8 PNG24:art.png
{
echo '<svg xmlns="http://www.w3.org/2000/svg" width="1920" height="1080">'
draw_background 1920 1080
cat <<'SVG'
<g transform="rotate(-17 960 540)" stroke="#59e8ef" fill="none">
 <circle cx="895" cy="2730" r="2090" fill="#050e21" stroke-width="4"/>
 <circle cx="895" cy="2730" r="2104" opacity=".44"/>
 <circle cx="895" cy="2730" r="2140" stroke-dasharray="2 14" stroke-width="6" opacity=".28"/>
 <circle cx="895" cy="2730" r="2320" opacity=".3"/>
 <circle cx="895" cy="410" r="10" fill="#ffb452" stroke="none"/>
</g></svg>
SVG
} | rsvg-convert | magick png:- -strip -quality 94 bg.jpg
