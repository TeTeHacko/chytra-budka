# rev4.3 — rychlý start (desky #2–#5)

Jedna akce na krok. Když hodnota nesedí: **stop**, nic dalšího nepřipojuj a
napiš, co jsi naměřil. Podrobná verze je [../../BRINGUP.md](../../BRINGUP.md),
proč je to takhle: issue #57 (deska #1 shořela, 2026-11-06).

## Tři pravidla

1. **Vždycky jen jeden zdroj napájení.** Buď USB do XIAO, nebo J1, nebo článek.
   Nikdy dva najednou, dokud deska není prověřená.
2. **J1 z USB nabíječky 5 V jen pro kontrolu desky bez XIAO** (krok B).
   S XIAO bez článku deska stabilně nejede: nabíječka na desce bez článku
   kmitá a XIAO padá (#57, deska #2).
3. **XIAO z desky = článek s pojistkou 2 A v plusovém vodiči** (krok E),
   nikdy bez dozoru. rev4.3 nemá na článku žádné proudové omezení: když se
   něco zkratuje, pustí do toho ampéry. Kdo má laboratorní zdroj, může místo
   článku dát na J2 3,8 V s limitem 0,5 A.

## Kde co je (zadní strana, bílý konektor na baterii vlevo)

![Měřicí body](merici-body-zadni.jpg)

Detail: [merici-body-detail.jpg](merici-body-detail.jpg).

- **GND:** třetí ze čtyř kroužků nad dolní řadou pinů XIAO (počítáno zleva;
  ta řada je vedle bílého konektoru). Na fotce č. 5.
- **+5V:** samotný kroužek **pod** pravým koncem téže řady. Na fotce č. 3.
- **SYS:** pravý ze dvou kroužků v levém dolním rohu u díry na šroub. Na
  fotce č. 1.
- **VBAT:** levý z těch dvou kroužků. Na fotce č. 2.
- **+3V3:** druhý ze čtyř kroužků nad řadou pinů XIAO. Na fotce č. 4.
- **U2** (měnič na 5 V): malý černý čtverec se šesti nožičkami vlevo od levé
  cívky „1R0", nad nápisem JP1 BYPASS. Tady se sahá prstem.
- **J1** (svorkovnice SOLAR): **plus je svorka u trojúhelníčku ▶ / u nápisu
  SOL+**, blíž k hornímu okraji desky (strana s paticí OLED). Druhá svorka je
  mínus.

## Co připravit

- multimetr;
- USB nabíječka 5 V (aspoň 1 A) a uříznutý USB kabel. **Multimetrem urči,
  který drát je plus** (obvykle červený, ale ověř to);
- chráněný článek 18650 s kabelem na JST-PH a **pojistka 2 A** (skleněná
  s držákem nebo autopojistka) do jeho plusového vodiče. Bez pojistky krok E
  nedělej. Pojistka 1 A nestačí: nabíječka nabíjí proudem 1 A a XIAO s kamerou
  si z článku bere ve špičkách skoro tolik.

## Postup

**A. Bez napájení, bez XIAO** (ohmmetr; zapiš si hodnoty)

1. +5V → GND: má být **OL / vysoké** (dobrá deska #2: OL).
2. +5V → SYS: má být **vysoké** (deska #2: přes rozsah). **0 Ω = mrtvý U2, stop.**
3. SYS → GND: **ne kolem 0 Ω.**
4. SYS → VBAT: **ne kolem 0 Ω.**

**B. Jen J1, bez XIAO, bez článku**

5. Přišroubuj dráty do J1: plus k ▶ / SOL+, mínus na druhou svorku.
6. Zastrč nabíječku do zásuvky.
7. Změř +5V proti GND: **4,9–5,1 V.**
8. Změř SYS proti GND: kolísá zhruba **3,5–4,x V**. Bez článku je to
   normální.
9. Po 1 minutě sáhni na U2: **studený**.
10. Vytáhni nabíječku ze zásuvky.

**C. Připájej XIAO**

11. Připájej XIAO na lišty. Pogo pin **nedávej**, JP5 nech propojený.
    Pak si každý ze 14 spojů prohlédni (lupou nebo ostrou fotkou z mobilu):
    hladký lesklý kužel kolem pinu, ne kulička ani šedý mat. Na desce #2
    mlčel bzučák kvůli studenému spoji na pinu D3 (#57).
12. Bez napájení zopakuj krok 1 a 2. K tomu +3V3 → GND: **ne kolem 0 Ω.**

**D. Jen USB do XIAO** (J1 bez nabíječky, žádný článek)

13. Zastrč USB do XIAO.
14. fw zkontroluje, že XIAO běží a vidí čidla na desce. Nabíječka (0x6B)
    na samotném USB chybí, to je správně.
15. Vytáhni USB.

**E. Jen článek s pojistkou, s XIAO** (USB vytažené, J1 bez nabíječky)

16. Multimetrem ověř na kabelu článku, že plus jde na „+“ u J2 (bílý
    konektor). Pojistka je v plusovém vodiči.
17. Zastrč článek jedním pevným pohybem, neviklej s ním. XIAO teď běží
    z článku přes U2.
18. **Prst na U2 a na cívku vedle něj, 2 minuty.** Smí být vlažné.
19. fw přes WiFi zkontroluje nabíječku (0x6B), nastaví `board=rev4`,
    restartuje a pošle pípnutí. **Bzučák má pípnout.**
    fw ještě 10 minut sleduje měření nabíječky (`diag/charger`, počítadla
    dobrých a špatných cyklů ADC), počítá se od 2 minut po zapnutí:
    **špatných má být 0.** Deska #2 jich měla víc než dobrých, deska #3 na
    stejném zdroji 0 (#168).
20. **Okamžitě vytáhni článek, když:** U2 pálí tak, že na něm neudržíš prst;
    něco voní nebo kouří; pojistka přepálí.
21. USB do XIAO zastrč až po vytažení článku. Nikdy obojí najednou.

## OLED

Do patice až po kroku 19 (`board=rev4` je nastavené).
