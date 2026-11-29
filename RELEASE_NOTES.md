**SSPI PS3 1.1.0**

- **Download più veloci**: fino a 8 connessioni parallele (predefinite 4), buffer di rete più grandi, ritorno automatico
  a una connessione se il server non supporta Range. Alla pausa non si perdono i dati già scaricati.
- **Niente più blocchi in installazione**: rimossa la chiamata a webMAN MOD con l'app aperta (era la causa del blocco).
  Nuova installazione automatica tramite la coda dell'XMB: il PS3 installa i pacchetti quando esci da SSPI.
- **HDD o USB**: impostazioni separate per "Scarica in" e "Installa / salva in", destinazione scelta anche per ogni
  download (△ nei dettagli). Cartelle di gioco in GAMES, ISO in PS3ISO/PS2ISO/PSXISO/PSPISO, divisione automatica dei
  file oltre 4 GB su FAT32.
- **Più fluida**: ridisegno solo quando serve, cataloghi, libreria, USB e spazio libero letti in background,
  salvataggi della coda fuori dal thread dell'interfaccia.
- Correzioni: controllo "già in coda" con link simili, dettagli chiusi in modo sicuro se un catalogo si aggiorna.

Prima versione di **SSPI PS3**, porting per PlayStation 3 (CFW / PS3HEN) di SSPI.

**Installa** `SSPI-PS3.pkg` da *Gioco › Package Manager › Installa pacchetti* (su HEN attiva prima HEN).

- Ricerca nei cataloghi installati (JSON `sspi-ps3-catalog-v1` o TSV) per titolo o Title ID, con filtro regione
- Coda di download con pausa, ripresa (anche dopo il riavvio), velocità e tempo stimato
- Verifica SHA-256, estrazione ZIP / RAR (multiparte, con password) / 7z
- `.pkg` pronti in `/dev_hdd0/packages`, installazione immediata con webMAN MOD
- Installazione da USB, importazione cataloghi da USB
- Libreria dei contenuti installati con la versione
- Pagina per il telefono con codice QR: link, sorgenti e controllo della coda
- Interfaccia italiano / inglese

Controlla l'integrità con `SHA256SUMS.txt`.
