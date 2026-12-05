# Till Neon · StarCraft II på fysisk PS4 · 5 december 2026

Vi vill ha din oberoende bedömning innan vi väljer nästa prestandaförsök. Målet är spelbar Mar Sara på Medium, därefter High. Spelaren har bekräftat synlig terräng, enheter och fog of war samt hörbar musik och dialog i tidigare byggen. Det stora återkommande bildstoppet försvann med AudioSmooth. Den stabila spelvyn tar fortfarande omkring 267 ms per bild i flera Medium-körningar, ungefär 3,7 fps.

**Arbetsläge.** Repo `SC2_2_PS4`, gren `main`, testad källrevision `962dce4`. ClockReady är fartbaslinjen. QueryWait är närmaste instrumenterade jämförelse för BlockStatus. På konsolen kör nu `StarCraft2-PS4-MarSara-MediumBlockStatus.pkg`. Installerad app.pkg matchar SHA-256 `32a548552917357fe4cb77e2848cb7d446db4f6209de31e57e9ee21c08ee031b`. Loggsökvägarna nedan är relativa till den lokala utcheckningen. Historik och kontrollsummor för tidigare paket finns i [HANDOFF.md](HANDOFF.md).

## Vad mätningarna säger

| Körning | Omfattning | Observation på konsolen |
|---|---|---|
| ClockReady | Åtta provpar vid liknande rit- och gästanropslast | FMOD-väntans median gick från 13,17 till 0,27 ms mot DelayReady. De två körningarnas medianbildtid låg båda vid 267,1 ms. |
| GapPhase | 74 fullbordade intervall på presentationstråden | I medel 48,98 ms väggtid och 26,82 ms CPU. Av 1 198 väggtidsstickprov låg 36,7 % i gästkod och hjälpfunktioner, 8,5 % i dispatch/specialhantering och 54,8 % i importer. `Sleep(10)` tog separat 10,56 ms per intervall. Gästfunktionerna `00a67df0` och `00b02850` fick 74 respektive 60 träffar. |
| QueryWait | 79 intervall, 4 220 tidtagna `Channel::isPlaying`, alla nådde ljudlåset | Per intervall tog anropen tillsammans 13,075 ms väggtid och 0,821 ms CPU. Före låset gick 0,352 ms, låsanskaffningen tog 0,047 ms, vänteslingan för mixerjobbet 12,576 ms och resten 0,101 ms. |

Profilerna följer intervallet mellan COM-returadresserna `009ff1d0` och `009fd605` på presentationstråden. Ett kvalificerat intervall har minst 80 000 gästanrop. `[gap-query]` summerar alla kvalificerade intervall under profilen. `[audio-worker]` visar enskilda provbilder var 25:e bild. Vänteslingans väggtid omfattar också återtagning av låset och tid innan tråden schemaläggs igen. [Profileringskod](runtime/recomp_runtime.c) · [GapPhase-logg](build-ps4/diagnostics/mediumgapphase/recomp.log) · [QueryWait-logg](build-ps4/diagnostics/mediumquerywait/recomp.log)

## Vad BlockStatus ändrar

Ljudarbetaren mixar ett block åt gången. Förut kunde en läsare få kanalens slutstatus när arbetaren hunnit förbi kanalens plats. BlockStatus undersöker redan vid köning vilka kanaler som säkert är stoppade eller spelar genom hela blocket. Kontrollen tar hänsyn till bland annat schemalagt slut, uppspelningshastighet, loopgräns och avkodade data för strömmande ljud. Osäkra fall väntar som tidigare. Efter varje jobb jämförs de förutbestämda svaren med faktiskt utfall. En avvikelse stänger snabbvägen. [Statusberäkning och synkronisering](runtime/d3d9/sc2_audio_worker.inc) · [Mixerns kanalloop](runtime/d3d9/sc2_audio_mix.c)

**Senaste konsolloggen.** Från bild 1250 till 1356 fångades 106 fullständiga intervall. Alla 5 787 `isPlaying`-anrop nådde ljudlåset. Per intervall tog anropen tillsammans 10,09 ms väggtid och 0,81 ms CPU. Vänteslingan stod för 9,60 ms av väggtiden. Hela intervallet tog 46,16 ms väggtid och 26,27 ms CPU. I de fem provbilderna #1250, #1275, #1300, #1325 och #1350 var `known_playing=0`, `status_mismatches=0` och `clock_mismatches=0`. Första räknaren avser svar via den nya snabbvägen i just provbilden. Avvikelseräknarna är kumulativa. [BlockStatus-logg](build-ps4/diagnostics/mediumblockstatus/recomp.log)

**Begränsning i jämförelsen.** BlockStatus hade 271–272 indexerade ritanrop och cirka 184 ms per bild i dessa fem prov. QueryWait hade 998–1 007 ritanrop och 250–267 ms per bild i sina fyra motsvarande prov under profilen. Körningarna hade olika ritlast. Hur BlockStatus påverkar bildtiden vid samma last och hur replikerna låter på TV:n i detta bygge är fortfarande öppet.

## Frågor där vi vill ha din bedömning

1. Hur tolkar du skillnaden mellan låg FMOD-väntan i enskilda provbilder och lång sammanlagd väntan i de utvalda tunga intervallen? Vilka prov är jämförbara och vilken uppgift saknas för att avgöra hur mycket väntan påverkar hela bilden?
2. Granska BlockStatus med fokus på korrekthet och kostnad. Kan en status ändras trots snabbvägens villkor? Vad kostar genomgången av kanalplatser vid köning och verifiering i förhållande till de svar som faktiskt används?
3. Välj ett nästa försök utifrån loggarna. Bör vi prioritera ljudets väntetid, en konkret gästfunktion eller arbete i grafikvägen? Ange funktion, uppskattad möjlig vinst i ms per hel bild, största osäkerhet och ett resultat som skulle få dig att välja en annan väg. Om du föreslår fler kärnor, beskriv vilket arbete som kan överlappa, vem som äger data och när resultatet behövs.

Vi vill först läsa din bedömning. För ett senare A/B-test vill vi matcha Mar Sara-vy, antal indexerade ritningar, gästanrop och köinlämningar samt följa bildtid, rörelse på TV:n och korrekt slut på repliker.
