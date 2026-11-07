# GS GPU: estado medido (2026-11-07)

El ejecutable Release usa paraLLEl-GS (Vulkan compute) en la RTX 5050 por defecto. `BL3_GS_CPU=1` conserva la ruta CPU para comparar o recuperar compatibilidad. El prototipo D3D11 `BL3_GS_GPU=1` sigue en el código, pero no es la ruta normal.

Integración: `vendor/PS2Recomp/ps2xRuntime/src/lib/gs/gs_parallel_backend.cpp`, `cmake/ParallelGS.cmake`, `native/build_runtime.cmd`. Código de paraLLEl-GS fijado al commit `3a66c1976170cbc2cb53a3593fabbc7c4b2ccfbd` en `../vendor_research/parallel-gs`. La adaptación inicial procede de `Glasena/dotr-recomp` parche `0043-gs-parallel-gs-backend.patch`.

La ruta Vulkan decodifica GIF, procesa FINISH y rasteriza con la GPU. Cada buffer DMA empieza con un GIFtag nuevo, igual que el decodificador CPU existente. Sin reiniciar el estado del path, un IMAGE incompleto de un buffer absorbía los comandos del siguiente y bloqueaba el juego esperando FINISH. Captura de la intro: `reports/runs/pgs_capture/frame.png`.

La lectura de scanout GPU hacia CPU y la subida a la textura OpenGL todavía son síncronas. En la intro, el juego avanza unos 17-18 VSync/s con Vulkan frente a unos 11 VSync/s con el backend CPU; los ~8 FPS originales **no están resueltos**. La ventana puede presentar a ~50 FPS repitiendo cuadros; ese número no mide el avance real del juego. Las esperas FINISH y el scanout cuestan varios milisegundos por cuadro. Queda pendiente una ruta de presentación GPU directa y una medición de escenas jugables.

Compilar desde la raíz del proyecto: `native\build_runtime.cmd game` (requiere Visual Studio C++, Vulkan SDK y el checkout vecino de paraLLEl-GS). Ejecutar `native\build\tools\ps2xRuntime\BombermanLand3.exe` desde su propia carpeta. Logs de medición: `reports/runs/pgs_unlock_readback/stderr.log` y comparación CPU `reports/runs/cpu_rawcompare_20261107_043623/stderr.log`.
