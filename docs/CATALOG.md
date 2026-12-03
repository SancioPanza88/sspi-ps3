# Formato dei cataloghi (sorgenti)

SSPI PS3 legge due formati. Il file può stare su un server web (HTTP/HTTPS) o su una chiavetta USB.

## 1. JSON — `sspi-ps3-catalog-v1` (consigliato)

```json
{
  "format": "sspi-ps3-catalog-v1",
  "id": "mio-catalogo",
  "name": "Il mio catalogo homebrew",
  "description": "Facoltativa",
  "titles": [
    {
      "titleId": "NPUB30001",
      "name": "Nome del titolo",
      "region": "US",
      "description": "Testo mostrato nei dettagli (facoltativo)",
      "cover": "https://example.com/covers/NPUB30001.jpg",
      "packages": [
        {
          "kind": "base",
          "label": "v1.00",
          "url": "https://example.com/files/app.pkg",
          "size": 3145728,
          "sha256": "64 caratteri esadecimali (facoltativo)",
          "version": "01.00",
          "requiredFirmware": "4.80"
        },
        {
          "kind": "update",
          "label": "Aggiornamento 1.02",
          "url": "https://example.com/files/update.rar",
          "archivePassword": "facoltativa"
        }
      ]
    }
  ]
}
```

| Campo | Obbligatorio | Note |
| --- | --- | --- |
| `titles[].name` | sì | Usato per la ricerca e per raggruppare le varianti di regione |
| `titles[].titleId` | consigliato | Es. `NPUB30001`, `BLES01807`; abilita la ricerca per ID e il confronto con la Libreria |
| `titles[].region` | no | `US`, `EU`, `JP`, `ASIA` (anche `USA`, `EUR`, `JPN`); se manca viene dedotta dal Title ID |
| `titles[].cover` | no | URL diretto di una copertina JPEG (mostrata nei dettagli e salvata nella cache su HDD) |
| `packages[].url` | sì | Link **diretto** `http://` o `https://` a un `.pkg`, `.zip`, `.rar` o `.7z` |
| `packages[].kind` | no | `base`, `update`, `dlc`, `theme`, `homebrew` (default `base`) |
| `packages[].size` | no | Byte; serve per il controllo dello spazio libero |
| `packages[].sha256` | no | Se presente il file viene verificato dopo il download |
| `packages[].archivePassword` | no | Password per archivi RAR protetti |
| `packages[].fileName` | no | Nome con cui salvare il file (altrimenti preso dall'URL) |

Un titolo con un solo file può anche avere `url` (e gli altri campi) direttamente al posto di `packages`.

## 2. TSV / CSV con intestazione

Una riga per pacchetto, separatore tabulazione (o `;` / `,`). Le colonne vengono riconosciute dall'intestazione:

```
Title ID	Region	Name	PKG direct link	File Size	SHA256	Type
NPUB30001	US	Nome del titolo	https://example.com/app.pkg	3145728		base
```

Colonne riconosciute: `Title ID`, `Region`, `Name`, `PKG direct link` (o `URL`/`Link`), `File Size` (o `Size`),
`SHA256`, `Type` (o `Kind`), `Version`, `Password`. Righe consecutive con lo stesso titolo vengono unite.
Senza intestazione l'ordine atteso è `TITLEID, REGION, NAME, URL[, SIZE]`.

## Consigli

- I link devono scaricare direttamente il file: le pagine dei siti di hosting non funzionano (SSPI lo segnala).
- Per i RAR multiparte usa la pagina del telefono e incolla tutte le parti insieme: vengono raggruppate in un solo download.
- Limite: 60.000 titoli e 24 MB per catalogo.
- Le copertine (`cover`) devono essere JPEG raggiungibili direttamente; se mancano, SSPI mostra un segnaposto.

Esempio completo: [example-catalog.json](example-catalog.json).
