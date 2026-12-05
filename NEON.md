# Neon – hur fördelar vi SC2:s arbete över fler PS4-kärnor?

Målet är spelbar Mar Sara på Medium, därefter High. När RingPack har mätts på konsolen, välj ett första försök som kan korta tiden mellan två bilder. Vi vill veta vilket arbete som kan flyttas från tråden som presenterar bilden, hur många millisekunder det kan spara och vad synkroniseringen kostar.

**Vad vi vet.** I MediumWorkerSelf tog tre spelbilder 334 ms var. Den presenterande tråden använde 280–281 ms CPU per bild. SC2 ser fyra logiska processorer. Två arbetstrådar använde 185 respektive 129 ms CPU under samma 18,65 sekunder på väg in i den stabila scenen. Under stabilt spel saknas samtidiga CPU-prov för samtliga arbetstrådar. [Konsollogg](build-ps4/diagnostics/mediumworkerself/recomp.log)

**Var skulle du börja?** Vid bild 1425 tog vertexuppackningen 29,7 ms vid 1 067 ritanrop. RingPack skriver nu resultatet direkt till GPU:ns ringbuffert. Undersök om stora konverteringar i `ps4_unpack_fast` kan delas i oberoende vertexintervall. Beskriv vem som äger källdata och målområdet tills arbetarna är klara, när rendertråden måste vänta och hur ritordningen bevaras. Leta också efter en större oberoende uppgift i de cirka 155 ms som samma bild tillbringade utanför COM-anropen. [Renderkod](runtime/d3d9/sc2_d3d9v.c) · [Mätning och tidigare försök](HANDOFF.md)

**Önskat svar.** Peka ut en funktion, uppskatta den möjliga vinsten från loggen och föreslå ett avgränsat A/B-test mot RingPack. Jämför samma spelvy och liknande antal ritanrop. Mät bildtid, CPU-tid per deltagande tråd och väntetid. Kontrollera på TV:n att terräng, enheter och fog of war fortfarande ritas rätt.
