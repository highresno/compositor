# Bygge og starte appen på egen PC

Med `bygg.bat` bygger du appen på Windows-PC-en din og starter den. Første gang tar det litt tid (Qt hentes og alt
kompileres). Etter det bygges bare det som er endret, som regel på sekunder, så du ser endringer med en gang uten å
vente på GitHub.

## Det du trenger (én gang)

- **Git** og **Visual Studio 2022 med C++** (Build Tools holder). Mangler du dem, kjør i PowerShell:

  ```powershell
  winget install Git.Git
  winget install Microsoft.VisualStudio.2022.BuildTools --override "--passive --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
  ```

- **Qt 6.8.3** installeres av skriptet selv hvis du har Python (`winget install Python.Python.3.12`). Har du Qt fra
  før i `C:\Qt`, brukes den.

- Hent koden (én gang):

  ```powershell
  git clone https://github.com/highresno/compositor
  ```

## Bruk

Dobbeltklikk `bygg.bat` i mappen, eller kjør fra en terminal:

| Kommando | Hva den gjør |
| --- | --- |
| `bygg.bat` | Henter siste versjon av grenen du står på, bygger og starter appen |
| `bygg.bat experimental` | Bytter til experimental-grenen først |
| `bygg.bat claude/navn-på-gren` | Bytter til grenen til en AI-PR, så du kan prøve den før den merges |
| `bygg.bat -NoPull` | Bygger det som ligger på PC-en uten å hente fra GitHub |
| `bygg.bat -Clean` | Bygger alt på nytt fra bunnen (hvis noe har låst seg) |
| `bygg.bat -NoRun` | Bygger uten å starte appen |

Har du egne endringer som ikke er committet, henter skriptet ingenting fra GitHub, så ingenting av ditt blir borte.

Qt og ONNX Runtime legges i `.deps\` og bygget i `build\release\`, begge inne i repo-mappen og ignorert av git.
