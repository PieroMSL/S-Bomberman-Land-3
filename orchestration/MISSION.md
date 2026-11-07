# Bomberman Land 3: contrato de ejecución multiagente

Proyecto real: `D:\Proyectos Bot\REAreverse_engineer_anything\S Bomberman Land 3`.
Orquestador instalado: Orchestrator.inc 0.14.9, CLI `C:\Users\Admin\AppData\Local\Programs\agent-orchestrator\resources\daemon\ao.exe`.
CRITERIO VIGENTE 2026-11-05: el usuario anuló las restricciones anteriores de modelos y el trabajo a parches aislados. Conservar el proyecto. Prioridad: elección Sí/No y persistencia, cobertura por familias de intro/barco/gameplay, EXE actualizado y backend GPU real. No activar facturación sin autorización. Los roles históricos siguientes no son una orden de relanzar agentes.

## Estado protegido
Git raíz inicializado, commit local `0c0d2fb`. No remotos. ISO, originales en work, guardados, generated, build, análisis, toolchain y vendor excluidos. Git vendor independiente `native/vendor/PS2Recomp`; conservar TODOS sus cambios locales sin confirmar. Copia ZIP verificada y hashes en `orchestration/baseline.json`. No reset/clean/stash/push ni sobrescribir cambios ajenos.

El informe nuevo de OpenCode prevalece sobre el historial antiguo, sujeto a evidencia en disco. EXE esperado 502D66201A6D07EEF90A279BF3AC3D13EB05478541F6C529E7FFAA86E534AAAA. `reports/runs/perf_alias_20261104` terminó por límite de 900 s: no repetirlo sin cambios. Hay registros posteriores de 22:25. Revisar primero. `native/ESTADO.md` contiene historia potencialmente desactualizada.

## Equipo y propiedad exclusiva
- Coordinador: GPT-6 Astra, rol AO orchestrator. Coordina, revisa, integra y mantiene `orchestration/STATUS.md`; NO programa el port. Sin PR ni publicación. Usar fuentes/rutas absolutas del proyecto real; el worktree AO del coordinador es solo espacio administrativo.
- A: trabajador externo no OpenAI, pendiente de prueba real de disponibilidad. Propietario exclusivo de `native/vendor/PS2Recomp/ps2xRuntime/src/lib/gs/gs_cpu_backend.cpp`, su header y `gs_texture_page_cache.h`, instrumentación GS relacionada previa coordinación. Verificar/terminar CT32 cache, acceso framebuffer y muestreo; mantener rutas genéricas y semántica original. Recuperar perfil existente, medir mejora guest y GS; no confundir FPS presentación con guest.
- B: trabajador externo no OpenAI, pendiente de prueba real de disponibilidad. Propietario de cobertura MIPS/config/mapas/generated focalizado y `ps2_runtime.cpp` para dispatch; acordar cualquier archivo adicional. Verificar 0x265810 y sus 14 continuaciones, 0x265984 y último cierre al terminar barco. Resolver familia completa de destinos/overlays con Ghidra existente; no reanalizar ISO ni regenerar todo. Llegar a escenario controlable sin saltarse secuencias/opciones.
- C: trabajador externo no OpenAI de pruebas, solo cuando existan correcciones listas. Sesión antigua standalone-1 terminada. No cambiar rasterizador ni dispatch. Puede operar pruebas existentes y adaptar instrumentación mínima con propiedad acordada. Determinar guardado/carga/audio/controles/rutas completas.

A y B deben ser workers externos AO standalone que trabajen sobre la ruta absoluta real con propiedad exclusiva; no necesitan duplicar 130 MB de ejecutable ni recursos. Todos escriben un resultado compacto en su artifact y notifican al coordinador usando `ao send`. No agentes adicionales sin necesidad justificada. No dos builds ni dos juegos concurrentes. Solo C ejecuta build completo y juego después de integrar A/B; A puede compilar microprueba aislada si no toca build compartido.

## Validación y prohibiciones
Conservar experiencia japonesa: no suprimir guardado, opciones, intros, overlays ni fallos mediante returns falsos. Nada de PCSX2 como motor final. No traducción. Tarjetas de prueba aisladas. Reutilizar `tools/validate_save_route.py` y herramientas existentes tras leerlas. Entrada diagnóstica `BL3_INPUT_FILE` reutiliza override PAD real: ffff suelta, dfff círculo, bfff equis, ffef arriba, ffbf abajo, ff7f izquierda, ffdf derecha; NO modifica lógica del juego. El lanzador normal elimina esta variable.
No declarar guardado por existencia de archivos: demostrar lectura tras reinicio. No declarar jugabilidad por menú: movimiento en escena real y recorrido estable. Objetivo del trabajo: mejora técnica medible y corregir transición; continuar hasta entrega integrada, indicando evidencia y límites reales.
RTK `C:\Users\Admin\.local\bin\rtk.exe` para comandos compatibles; cmdlets PowerShell directos. Ponytail instalado 5.3.3 (ruta 4.9.0 obsoleta). Comunicación española breve. No informes largos, no polling continuo. Mantener estado persistente con tareas, sesiones, ownership, cambios, hash, prueba y siguiente paso concreto.


