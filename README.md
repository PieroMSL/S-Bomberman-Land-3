# Bomberman Land 3 — Native PC

Abre **Lanzar Bomberman Land 3.cmd** o el acceso directo **Bomberman Land 3 - Compilacion vigente** del escritorio. Ambos usan el mismo EXE de desarrollo, sin copiarlo a otra carpeta. El lanzador fija las rutas absolutas, utiliza la ISO japonesa original y muestra el hash del ejecutable.

El proyecto está en desarrollo. Consulta `reports/event_callbacks_result.json` y `native/ESTADO.md` para el último resultado comprobado. La prueba del 29 de noviembre confirmó navegación del menú japonés con el DualSense; al iniciar una partida la imagen queda gris y el rendimiento es bajo. Todavía no hay una partida jugable validada. La traducción está fuera del alcance actual.

## Copia de código en GitHub

Este repositorio publica únicamente código, configuración y documentación del port. La ISO, los recursos originales, los ejecutables, las fuentes recompiladas generadas, las partidas guardadas y los registros de ejecución permanecen en la computadora local. El código base del runtime es [ran-j/PS2Recomp](https://github.com/ran-j/PS2Recomp), revisión `e5636981a1c9de368f6b71e819c3dc188dfedbf4`. Sus cambios locales están en `native/PS2Recomp.local.patch`; los ocho archivos nuevos del runtime están en `native/vendor_additions/` (la traducción VU1 generada `src/lib/vu/aot/*.inc` se conserva solo localmente) con las mismas rutas relativas. ParaLLEl-GS se obtiene de [Arntzen-Software/parallel-gs](https://github.com/Arntzen-Software/parallel-gs), revisión `3a66c1976170cbc2cb53a3593fabbc7c4b2ccfbd`.

La copia de GitHub permite revisar y proponer cambios, pero no reproduce la compilación sin los recursos y las fuentes generadas que se conservan localmente. El runtime local no se ha sustituido por la copia publicada.

| Componente | Ruta |
|---|---|
| Ejecutable vigente y DLL | `native/build/tools/ps2xRuntime/BombermanLand3.exe` |
| Integración del juego | `native/game_main.cpp` |
| Runtime y cambios locales | `native/vendor/PS2Recomp/` |
| Fuentes generadas activas | `native/generated/main_native`, `main_flow`, `main_leaf`, `banks` |
| Configuración y mapas | `native/*.toml`, `native/*.csv`, `native/*bindings.inc` |
| ISO original | `BombermanLand3JPN.iso` |
| ELF y módulos originales | `work/original/` |
| Proyecto Ghidra conservado | `native/analysis/project/` |
| Herramientas y recuperación dirigida | `tools/`, `tools/ghidra/` |
| Informes y capturas | `reports/` |
| Última ejecución del lanzador | Ruta indicada en `reports/latest_run.txt` |
| Respaldos recuperables | `backups/` |
| Guardado del juego | `native/build/tools/ps2xRuntime/saves/` |

DualSense: círculo confirma, equis cancela y la cruceta navega cuando el juego llega a una pantalla que acepta entrada. El juego recibe un mando PS2 compatible en puerto 1. No se generan pulsaciones automáticas.

Para compilar incrementalmente desde esta carpeta:

```powershell
./native/build_runtime.cmd game rebuild
```

Para comprobar rutas y dependencias sin abrir el juego:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools/launch_game.ps1 -ValidateOnly
```

La validación de desarrollo usa el mismo lanzador con `-Diagnostics -MaxSeconds 300`; conserva hash, argumentos, registros y captura en una carpeta nueva. El lanzador normal no impone límite de tiempo.

No utilices `data/disc.bl3`: es una imagen histórica modificada, conservada para recuperación y excluida del arranque japonés. `native/generated/main` y `main_ghidra` son generaciones históricas conservadas; CMake vigente no las compila. La prueba antigua `main.probe.toml` y su evaluador están archivados en `backups/obsolete_probe_20261103/`. Los hashes de duplicados comprobados figuran en `reports/project_duplicate_hashes.json`; los encabezados generados repetidos se mantienen junto a cada generación.

`GUIA_TECNICA.md` y `native/ESTADO.md` contienen historial. Este README identifica las rutas vigentes; el informe de la intervención distingue los avances probados de los pendientes.
