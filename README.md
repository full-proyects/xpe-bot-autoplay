# XPE Bot Autoplay — Brawlhalla

> **XPE Bot Autoplay** por **xpe.nett** — bot autónomo para Brawlhalla con ESP, decisiones en tiempo real y autoplay completo. Base: Brawlhalla-Autoplay (research prototype). Este repo es el que recibe las mejoras del bot.
>
> © 2026 xpe.nett. MIT License.

## Qué es

Prototipo C++ en Windows que observa el proceso de Brawlhalla, identifica luchadores, predice interacciones de ataque, dibuja un overlay ESP y envía teclado vía `SendInput`:

- Captura por AOB de objetos de física activos.
- Identificación híbrida del jugador local (online/offline con calibración).
- Movimiento, recuperación, seguridad de borde, selección de ataque, predicción de dodge y confirmación de hits.
- Metadatos de ataque por arma y predicción de hitboxes por frame.
- ESP: caja verde para el jugador local, roja para el rival.
- Dashboard de consola en vivo + logs de decisiones y diagnóstico CSV.
- Restauración limpia del hook al salir.

Repo hermanos:
- **XPE Bot (autododge + modo Yumiko)**: `full-proyects/Brawlhalla_Autododge_Bot`
- **XPE Bot Panel (panel web local)**: `full-proyects/xpe-bot-panel`

## Requisitos

- Windows 10 o newer.
- Visual Studio 2022+ con Desktop development with C++.
- Proceso de Brawlhalla x64.

Los scripts de build apuntan a `C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat` — edita la ruta según tu instalación.

## Build

```bat
cd src
build_autoplay.bat      rem genera autoplay.exe
build_find_items.bat    rem genera find_items.exe (inspector de entidades/items)
```

Verificado: ambos fuentes pasan `g++ -fsyntax-only -std=c++20` (WinLibs/MinGW-w64).

## Controles

| Tecla | Acción |
|---|---|
| `F1` | Toggle autoplay |
| `F2` | Toggle ESP |
| `F3` | Alternar offsets actuales/legacy (airborne y dash) |
| `F4` | Reset calibración del jugador local |
| `F10` | Restaurar hook y salir seguro |

## Salida en runtime

- `autoplay_decisions.log`: estado, movimiento, ataque, amenazas y hits.
- `autoplay_diagnostics.log`: salud de identificación y descubrimiento de actores.

## Limitaciones

- Las actualizaciones del juego pueden invalidar firmas, cadenas de punteros y campos.
- Algunos flags son candidatos, no confirmados; las mecánicas experimentales que dependen de ellos van desactivadas por defecto.
- Las tablas de ataque/hitbox son aproximaciones, no la simulación interna completa.
- Las constantes de teclas deben coincidir con tus bindings de teclado.

## Actualizacion automatica

Tanto `autoplay.exe` como `find_items.exe` se auto-actualizan al arrancar:

1. Consultan el ultimo release de este repositorio (`releases/latest/download/version.txt`).
2. Si hay una version mas nueva, descargan el exe oficial, lo validan y lo dejan listo.
3. Al cerrar, un script reemplaza el binario y relanza la herramienta. El exe anterior queda como `<nombre>.bak`.

Notas:

- Todo son llamadas con timeout; sin internet la herramienta arranca normal.
- Desactiva la comprobacion con la variable de entorno `XPE_NO_UPDATE_CHECK=1`.
- La version oficial se estampa en el exe al compilar (define `XPE_TOOL_VERSION`); los builds locales se reportan como `0.0.0-dev`.

## Compilacion automatica (CI)

El workflow `.github/workflows/build.yml` compila en cada push a `main` (y en PRs) con MSVC x64 en GitHub Actions, y publica el artefacto `XPEBot-Autoplay-windows-x64`. Cada tag `v*` crea ademas un GitHub Release con `autoplay.exe`, `find_items.exe`, `version.txt`, `SHA256SUMS.txt` y el paquete zip. La version del release se estampa en los ejecutables, de modo que el auto-update apunta siempre al ultimo tag.
## Nota

Proyecto de terceros no afiliado a Blue Mammoth Games / Ubisoft. Investigación educativa y de interoperabilidad; úsalo solo donde tengas permiso y bajo tu propio riesgo.
