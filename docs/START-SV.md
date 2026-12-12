# StarCraft II på PS4 · svensk snabbstart

[Hämta EutherPort Alpha 1](https://github.com/NichlasEk/SC2_2_PS4/releases/tag/eutherport-alpha1) · [English](../README.md)

Du behöver din egen ISO av **Wings of Liberty 1.0, USA, enUS** på
7 506 198 528 byte. Kampanjen och co-op använder banorna på skivan.
För 1v1 och Skirmish behöver du även Melee-kartor.

## Från skiva till konsol

1. Hämta Linux-arkivet och packa upp det. Du behöver en Linux-dator med
   x86-64, minst 45 GB ledigt, Firefox och [byggverktygen](../eutherport/README.md#linux-requirements)
   inklusive OpenOrbis. Windows 11 kan överföra ett färdigt lokalt bygge.
2. Öppna en terminal i den uppackade mappen. Kör `./install.sh`. Verktyget
   hämtar och bygger beroenden vid första starten. Låt terminalen vara öppen.
3. I Firefox väljer du **Install from DVD** och din ISO. Tryck Ctrl+L om
   du vill klistra in sökvägen eller Ctrl+H för att visa dolda mappar.
   Vänta tills spelpaketet och grafiken har byggts och verifierats.
4. Stäng spelet. Aktivera GoldHEN FTP på PS4:an i ditt lokala nätverk.
   Ange konsolens IP-adress och välj **Install to PS4**. Säkerhetskopiera
   befintliga data först. Stäng av FTP när överföringen är klar.
5. Installera **StarCraft2-PS4-Local.pkg** i GoldHEN Package Installer.
   Starta spelet och välj Campaign, Multiplayer, Co-op eller Skirmish.

**Utan FTP** kan du i stället köra `./install.sh "/sökväg/till/skivan.iso"`.
Öppna mappen `build-ps4/eutherport-iso/release` efter första bygget.
Installera **EutherPort-SC2-Installer-Local.pkg** från USB. Starta den på PS4,
öppna adressen som visas på TV:n i Firefox och välj hela mappen **Local**.
När överföringen är klar stänger du EutherPort och installerar spelpaketet.

Den separata nedladdningen **EutherPort-SC2-Data-Alpha1.pkg** är en
alternativ mottagare för speldata. Den kräver de två grafikfilerna från
Linux-bygget, ISO:n och separat installation av spelpaketet från USB.
[Se skillnaderna mellan mottagarna](../eutherport/README.md#without-ftp).

## Spela ihop

Hämta och bygg [EutherSphere](https://github.com/NichlasEk/EutherSphere)
på en Linux-dator i nätverket. Kör följande från projektmappen.

```sh
git clone https://github.com/NichlasEk/EutherSphere.git ../EutherSphere
make -C ../EutherSphere
```

**Hemma på samma LAN** kör du `python3 tools/play-online.py relay`.
Välj LAN på båda konsolerna. Låt terminalen vara öppen under hela matchen.

**Över internet** kör du i stället en brygga per nätverk.

```sh
python3 -m venv .venv
. .venv/bin/activate
python3 -m pip install -r ../EutherSphere/online/requirements.txt
python3 tools/play-online.py bridge --remote apothictech.se
```

1. Välj **Co-op** för att styra samma sida i ett uppdrag, eller
   **Multiplayer** för 1v1. Växla mellan LAN och Online med fyrkant på PS4
   eller N på Linux. Välj samma version, nätläge och bana på alla enheter.
2. Värden väljer **Create with code** och **Create room**. Gästens val är
   **Join with code**, den fyrsiffriga koden och **Join room**.
3. En åskådare i co-op väljer **Watch with code** och **Watch match**
   innan spelarna bekräftar **Ready**. Åskådaren behöver också spelet.
4. Båda spelarna bekräftar **Ready**. För att spela igen trycker båda
   **L3 + R3**, väljer **Rematch** och bekräftar **Ready** i det nya rummet.

## Om 1v1 saknar kartor

Hämta [Melee.zip](https://blzdistsc2-a.akamaihd.net/MapPacks/Melee.zip)
enligt Blizzards villkor. Om länken ändrats går du till
[Blizzards kartlista](https://github.com/Blizzard/s2client-proto#map-packs)
och väljer **Map Packs → Melee**. Har du redan kartorna kan du använda din
lokala kopia. [Kartguiden](../MELEE_MAPS.md) visar hur du konverterar dem
och lägger till dem utan att installera om spelet. Börja med Simple64_WoL.
