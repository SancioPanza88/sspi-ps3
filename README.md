![SSPI PS3](pkgfiles/PIC1.PNG)

# SSPI PS3 — Super Simple Package Installer per PlayStation 3

Porting per **PS3 (CFW o PS3HEN)** di [SSPI](https://github.com/Xyhlo/SSPI), il gestore di pacchetti per PS4.
Cerca nei cataloghi di pacchetti che installi tu, scarica con **più connessioni in parallelo** e ripresa automatica,
estrae ZIP/RAR/7z, verifica lo SHA-256 e **installa** i `.pkg` (coda di installazione dell'XMB) oppure li salva,
insieme a cartelle di gioco e ISO, su **HDD o chiavetta USB**. Tutto con il controller, più una pagina web per il telefono.

> 🇬🇧 *English summary at the bottom.*

## Download

- **Release**: scarica `SSPI-PS3.pkg` dalla pagina [Releases](https://github.com/SancioPanza88/sspi-ps3/releases).
- **Ultima build**: ogni push compila il pacchetto in [GitHub Actions](https://github.com/SancioPanza88/sspi-ps3/actions)
  e lo pubblica nel ramo [`pkg`](https://github.com/SancioPanza88/sspi-ps3/tree/pkg). Link diretto, comodo anche dal
  browser del PS3: `https://github.com/SancioPanza88/sspi-ps3/raw/pkg/SSPI-PS3.pkg`

| File | Per cosa |
| --- | --- |
| `SSPI-PS3.pkg` | Pacchetto da installare (firmato "retail", va bene per CFW e HEN) |
| `SSPI-PS3-debug.pkg` | Variante non finalizzata, solo se il tuo CFW la richiede |
| `EBOOT.BIN` | Eseguibile già firmato, per chi aggiorna a mano `/dev_hdd0/game/SSPI00001/USRDIR` |

## Requisiti

- PS3 con **CFW** (es. Evilnat) oppure **PS3HEN** attivo, qualsiasi firmware 4.xx.
- Connessione a internet.
- Facoltativo: **webMAN MOD** o multiMAN per avviare cartelle di gioco e ISO salvate in `GAMES` / `PS3ISO`.

## Installazione

1. Copia `SSPI-PS3.pkg` nella radice di una chiavetta **FAT32**.
2. Su HEN attiva prima HEN. Poi **Gioco › Package Manager › Installa pacchetti › Standard** (su CFW: *Install Package Files*).
3. Avvia **SSPI PS3** dalla colonna Gioco.

## Primi passi

1. **Aggiungi una sorgente** (un catalogo di pacchetti, vedi [docs/CATALOG.md](docs/CATALOG.md)):
   - dal **telefono**: in *Impostazioni* inquadra il codice QR (stessa rete Wi-Fi) e incolla l'URL del catalogo;
   - oppure *Impostazioni › Aggiungi sorgente da URL* con la tastiera a schermo;
   - oppure metti un file `.json`/`.tsv` su una chiavetta e importalo da *Download › △ USB*.
2. **Cerca** per titolo o Title ID (`NPUB30001`), apri un risultato e premi ✕ per scaricare
   (□ scarica tutto in ordine: gioco base › aggiornamenti › DLC).
   Nei dettagli △ sceglie la **destinazione** di quel download (HDD o una chiavetta USB collegata).
3. Nella scheda **Download** segui l'avanzamento. Al termine, con destinazione HDD:
   - *Installazione automatica* (predefinita): il `.pkg` va nella coda di installazione del sistema e il PS3 lo
     installa **quando esci da SSPI e torni all'XMB** (se non parte, riavvia la console);
   - *Package Manager*: il `.pkg` è in `/dev_hdd0/packages`, lo installi da **Gioco › Package Manager › Installa pacchetti › Standard**.

## Comandi

| Tasto | Azione |
| --- | --- |
| Croce ✕ | Apri / scarica / azione principale (pausa, riprendi, riprova, installa) |
| Cerchio ○ | Indietro / annulla |
| Quadrato □ | Tastiera di ricerca · Scarica tutto · Rimuovi |
| Triangolo △ | Aggiorna sorgenti · Destinazione (Dettagli) · Installa da USB · Aggiorna elenco |
| L1 / R1 | Cambia scheda (Cerca, Download, Libreria, Impostazioni) |
| L2 | Filtro regione (Cerca) · Filtro coda: Tutti/Attivi/Attenzione (Download) |
| R2 | Vai ai Download |
| SELECT | Pausa / riprendi tutti i download |
| START | Rimuovi i completati dall'elenco · Conferma nella tastiera |

Sulle console giapponesi (Cerchio = conferma) i tasti ✕ e ○ vengono scambiati automaticamente.

## Funzioni

- **Sorgenti**: cataloghi JSON (`sspi-ps3-catalog-v1`) o TSV con link diretti, aggiornabili con un tasto.
- **Ricerca** con la stessa logica di SSPI PS4: Title ID esatto, titolo, tutte le parole, numeri romani (*II* = *2*),
  raggruppamento delle varianti di regione, filtro regione.
- **Download veloci**: fino a 8 connessioni in parallelo (blocchi da 4 MB scritti in ordine), buffer TCP ampliati;
  se il server non supporta le richieste parziali si passa da solo a una connessione.
- **Coda di download** sequenziale con **ripresa** dopo pausa, errore o riavvio dell'app (senza perdere i dati già
  arrivati), velocità e tempo stimato, controllo dello spazio libero.
- **Verifica SHA-256** quando il catalogo la fornisce.
- **Archivi** ZIP, RAR (anche multiparte `.partN.rar` e con password) e 7z: i `.pkg` contenuti vengono estratti e preparati.
- **Download e destinazione su HDD o USB**, indipendenti tra loro (si può scaricare su USB e installare sull'HDD o
  viceversa):
  - `.pkg` → HDD: installazione automatica dall'XMB oppure `/dev_hdd0/packages`; → USB: radice della chiavetta, pronto
    per *Package Manager › Installa pacchetti* (il sistema installa comunque i `.pkg` sull'HDD interno);
  - cartelle di gioco (`PS3_GAME`) → `GAMES`, immagini ISO → `PS3ISO` / `PS2ISO` / `PSXISO` / `PSPISO`, su HDD o USB,
    pronte per webMAN MOD / multiMAN;
  - su FAT32 i file oltre 4 GB vengono divisi (`.66600…` per le cartelle, `.iso.0…` per le ISO PS3); un `.pkg` oltre
    4 GB destinato a USB viene salvato sull'HDD.
- **USB → HDD**: installa `.pkg`, ISO e archivi da `/dev_usb00x`, importa cataloghi.
- **Libreria**: elenco dei contenuti in `/dev_hdd0/game` (da `PARAM.SFO`) con la versione installata; i risultati di
  ricerca mostrano *Installato vX.XX*; ✕ cerca gli aggiornamenti di quel titolo.
- **Pagina per il telefono** (porta 8333, protetta da codice): aggiungi link diretti (anche più parti RAR insieme),
  aggiungi sorgenti, metti in pausa/riprendi/rimuovi/installa i download.
- Interfaccia in **italiano** o **inglese**.

### Differenze rispetto alla versione PS4

| PS4 (originale) | PS3 (questo porting) |
| --- | --- |
| C# su runtime Mono + GoldHEN | C nativo con PSL1GHT, renderer software su RSX |
| Worker residente in background | Il PS3 non esegue homebrew in background: i download avanzano con l'app aperta e riprendono al riavvio |
| Installazione con BGFT di sistema | Coda di installazione dell'XMB (`/dev_hdd0/vsh/game_pkg`) oppure Package Manager |
| Servizi debrid (Real-Debrid, TorBox…) | Non inclusi: servono link diretti |
| Copertine, temi PS4, plugin GoldHEN | Non applicabili al PS3 |
| Directory di sorgenti della community | Solo sorgenti aggiunte da te |

### Note

- Le chiavette **FAT32** non accettano file oltre 4 GB: se l'area di download è su USB, i file più grandi vengono
  scaricati automaticamente sull'HDD.
- SSPI **non** chiama più webMAN MOD per installare con l'app aperta: webMAN lo consente solo dall'XMB e la richiesta
  poteva bloccare la console. L'installazione automatica usa la coda di sistema.
- L'interfaccia si ridisegna solo quando cambia qualcosa, per lasciare la CPU ai download.
- L'HTTPS usa polarssl (TLS 1.2) con i certificati di `cacert.pem`. Se un server non viene verificato puoi disattivare
  *Verifica certificati HTTPS* nelle Impostazioni.
- Dati dell'app (impostazioni, coda, cataloghi): `/dev_hdd0/game/SSPI00001/USRDIR/userdata`.

## Compilare

La build ufficiale avviene in GitHub Actions (`.github/workflows/build.yml`) con la toolchain PSL1GHT precompilata di
[bucanero/ps3toolchain](https://github.com/bucanero/ps3toolchain) in un container Ubuntu 20.04.
Per una release basta creare un tag `vX.Y.Z`: il workflow pubblica i pacchetti nella pagina Releases.

In locale, con `PS3DEV`/`PSL1GHT` impostati:

```sh
make pkg            # produce SSPI-PS3.pkg e SSPI-PS3.gnpdrm.pkg
```

Test su PC Linux (stessa logica e stessa interfaccia, fotogrammi salvati come immagini):

```sh
make -f tools/host.mk
SSPI_ROOT=/tmp/sspi SSPI_SCRIPT=script.txt SSPI_SHOTS=/tmp/shots ./host/sspi-host
```

`tools/gen_font.py` rigenera l'atlante del font Inter, `tools/gen_images.py` il logo.

## Uso responsabile

SSPI PS3 non contiene né distribuisce giochi o sorgenti: scarica solo ciò che indichi tu. Usalo per homebrew e per
contenuti che possiedi legalmente.

## Licenza

Codice originale di SSPI e di questo porting: [MIT](LICENSE). Componenti di terze parti: vedi
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

---

### 🇬🇧 English summary

SSPI PS3 is a PS3 (CFW/PS3HEN) port of [SSPI](https://github.com/Xyhlo/SSPI). It searches package catalogs you add
(JSON or TSV, see [docs/CATALOG.md](docs/CATALOG.md)), downloads them in a resumable queue, verifies SHA-256, extracts
ZIP/RAR/7z with parallel connections, and installs the `.pkg` files through the XMB install queue (or leaves them for
the Package Manager). Downloads and destinations can be on the HDD or on a USB drive, including game folders and ISOs
for webMAN MOD. It also installs from USB, lists installed content, and offers a phone page (QR code in
Settings) to send links and sources. Switch the language to English in *Impostazioni › Lingua*.
