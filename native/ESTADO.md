# Bomberman Land 3: estado del port para Windows

El objetivo solicitado sigue pendiente. El ejecutable de desarrollo navega el menú japonés, entra en la partida y avanza la introducción del barco con diálogos. La escena 3D va a unos 42-44 de 60 VSync por segundo. No se ha demostrado todavía movimiento libre, guardado ni carga.

## Continuación del port — 2026-12-12

EXE `76B026C609C7BD9A612324195C56EFACB8BA02313CF20D2C3F619E7C0B9C8707`. Compilación, `--test-interrupts` y `tools/launch_game.ps1 -ValidateOnly` correctos.

- **Pantalla gris corregida.** En el intérprete VU1, `JR`/`JALR` leían el valor VI anterior también cuando la escritura estaba en el slot de retardo de una rama tomada. El microprograma de `0x10` saltaba a `0x14b8`, giraba unos 2 M ciclos y terminaba en XGKICK de la dirección 0 (las señales `0xfffffffb`). Corregido en `ps2_vu1_lower.cpp`.
- **Bloqueo de la primera escena.** Objetos compilados con cabeceras antiguas pisaban el estado del VU1; Ninja no detecta dependencias de cabeceras con MSVC en español. Tras editar cabeceras del runtime hay que borrar los objetos anteriores a la cabecera.
- **FINISH.** Fence acotada por defecto: latencia por FINISH de 18,9 ms a 2,7 ms y scanout de 31,0 ms a 2,6 ms, con el mismo binario y la misma ruta.
- **VU1 traducido a C++ (AOT).** El juego usa una sola imagen de microcódigo VU1 (`600f9fbcce5093ea`). `ps2_vu1_core.cpp` (`writeAotTranslation`, activado con `BL3_VU_AOT_GEN=<dir>`) la traduce a `src/lib/vu/aot/vu1_600f9fbcce5093ea.inc`, que incluye `ps2_vu1_aot.cpp`; el intérprete queda como respaldo (`BL3_VU_NO_AOT=1`). Se conservan scoreboard, esperas, flags (vida de la flag MAC por flujo de datos global) y orden de escrituras. El `.inc` deriva del microcódigo del juego: se conserva solo localmente, como `native/generated`. Coste por par VU1 en la cubierta: intérprete 77,5 ns, AOT 19,9 ns. VSync/s en la cubierta: 10 antes, 42-44 ahora.
- **Destinos MIPS ausentes.** Una sesión del usuario desde el lanzador (`reports/runs/20261212_041625_673`) terminó en JALR `0x2aa1ac` → `0x2a97e0`, función alcanzada por la tabla de punteros `0x2c7970` y sin compilar. Un barrido de tablas de punteros en datos encontró 149 destinos más en 13 huecos sin compilar entre rangos. Se añadieron 14 rangos a `main.flow.csv` y sus entradas al TOML, se regeneró `main_flow` y se ejecutó `tools/integrate_flow_generation.py`: 32.354 entradas, y el código previo no cambió (solo archivos nuevos). Respaldos en `backups/flow_2a97e0_before` y `backups/flow_gaps_before_*`.
- **Prueba con entradas de diagnóstico** (`reports/runs/move3_20261212_055905`): ○ avanza los diálogos de Kurobon y Pretty Bomber, sin destinos ausentes. La introducción continúa más allá de 40 pulsaciones; el movimiento libre aún no se ha alcanzado en prueba automática.

## Continuación del port — 2026-11-29

Esta sección describe la comprobación más reciente; los apartados siguientes conservan el historial.

Se comprobó el trabajo guardado antes de modificarlo: los 75 callbacks ya estaban integrados y había capturas posteriores del menú. El registro de cierre del 7 de noviembre señalaba JALR `0x140098` a `0x2403b0`, perteneciente a la cola de callbacks registrada por `0x137660`. Se reutilizó Ghidra en modo de solo lectura y sin análisis general: 79 llamadas de registro, 57 callbacks constantes confirmados y tres argumentos dinámicos o nulos. Cinco destinos no estaban en los mapas activos: `0x12c210`, `0x1c78c0`, `0x1d8d90`, `0x1d8ea0`, `0x2403b0`. No se ha demostrado cierre exhaustivo de destinos dinámicos.

Se incorporaron 61 rangos originales a la generación adicional `main_flow`; quedan 31.520 entradas, conservando las 30.541 anteriores. El control estático no encontró saltos directos ni continuaciones de fragmentos compilados sin registrar. Se mantuvo el cuerpo completo de escena `0x265810..0x2659d0` y sus bindings propios. Solo se regeneró `main_flow`, sin tocar los originales ni los overlays. La compilación incremental y `--test-interrupts` terminaron correctamente. EXE SHA-256: `79b5df225c7d826285bc430fdb57e8ca6c0fb43371cba2adb278b156e09aedc5`.

Una ejecución desde el lanzador canónico con ISO japonesa original, limitada a 300 segundos, está en `reports/runs/20261129_210917_228`. El usuario confirmó entrada y selección en el menú; el registro muestra círculo en host y EE y no contiene destinos MIPS ausentes. La captura `observed_after_circle.png` muestra el menú de Bomberman Land. Tras seleccionar la partida hubo carga y pantalla gris, conservada como `final_gray.png`; el usuario confirmó pocos FPS. El proceso registró una solicitud de cierre de ventana. El lanzador no recuperó el código de salida: no se debe interpretar ese valor nulo como salida correcta.

El registro contiene 340 diagnósticos VU1 `0xfffffffb`. La revisión del código confirma que es un valor sintético emitido por `progressXgkick` al superar el búfer de paquete de 64 KiB, no una instrucción original inválida. La causa del tamaño incorrecto o excesivo del paquete sigue pendiente. Se reutilizaron las capturas VIF/VU del 8 de noviembre: 146 agotamientos de presupuesto entre 1.022 llamadas; los volcados iniciales repiten el bucle de copia `0x5e8..0x608`. Esto orienta la siguiente comprobación hacia la cabecera consumida mediante TOP y el origen del GIFtag; no justifica por sí solo cambiar TOP, aumentar el búfer ni sustituir el renderer.

Respaldos verificados: `backups/event_callbacks_before_20261129_210107.zip` (1.760 archivos de fuentes/configuración, sin ISO) y `backups/event_validation_saves_20261129_210426.zip` (tres archivos de guardado). Resultado y limitaciones: `reports/event_callbacks_result.json`; cobertura: `reports/event_callbacks_coverage.json`. No se modificaron los subsistemas gráficos, audio, RPC, MPEG o PAD en esta intervención. Gameplay y fluidez audiovisual siguen pendientes.

## Ruta de guardado — 2026-11-04 (trabajo en curso)

La falta de intervención física ya no bloquea las pruebas: `BL3_INPUT_FILE` habilita entradas diagnósticas mediante el override PAD existente. El archivo contiene una máscara hexadecimal PS2 activa en bajo; `ffff` suelta botones y `dfff` pulsa círculo. El lanzador normal elimina esa variable. No se omiten diálogos ni se alteran resultados de guardado.

La ejecución aislada `reports/runs/save_route_20261104` confirmó “Sí” a crear datos. El antiguo cierre por `0x2347e0` no reapareció; el juego mostró su mensaje original de fallo de guardado. Se creó el directorio `BISLPM-62643`, pero no su archivo. CDB registró `sceMcOpen(0,0,"/BISLPM-62643/BISLPM-62643",0x200)`; el runtime devolvió -4. `openMcHostFile` seleccionaba `rb` cuando O_CREAT no incluía bits de acceso. Se corrigió la creación de archivos inexistentes; no se truncan archivos existentes. Compilación y prueba integrada pendientes al escribir esta sección. Evidencia: `reports/mc_create_failure.json`, `trace_mc.log` y `mc_create_failed_frame.png`. El proceso de diagnóstico anterior terminó al cerrar el depurador; sus tarjetas están aisladas.


## Recuperación de callbacks de salida — 2026-11-04

Se reutilizó el proyecto Ghidra existente, sin análisis general ni cambios al ELF/ISO. Los 13 sitios de llamada a `0x1487a0` referencian 19 callbacks distintos; tres argumentos de salida son cero, comprobados en las instrucciones originales. Ghidra confirmó los 19 destinos, sin rechazos. Se añadieron 13 rangos faltantes a `main.flow.csv`; seis ya estaban cubiertos. Se regeneró únicamente `main_flow` y se ejecutó `tools/integrate_flow_generation.py`.

- 2296 entradas flow registradas; conservados 75 callbacks de acción y 80 de estado.
- Los 46 saltos directos de los 19 callbacks tienen destinos registrados. Esto no demuestra cierre transitivo de todos los saltos indirectos.
- `--test-interrupts` ahora comprueba todas las entradas de `flow_bindings.inc`, además de sus pruebas previas.
- Respaldo previo verificado: `backups/exit_callbacks_before.zip`.
- Evidencia: `reports/exit_callback_setters.log`, `exit_callbacks_recovered.json`, `exit_callbacks_closure.json` y `exit_callbacks_generation.log`.
- Compilación incremental, self-check completo y validación del lanzador correctos. EXE SHA-256: `E01619D28A38DBD450C66DEC7EEA137525FE7C885C51024C735B1930C98F8705`.
- Ejecución oculta de 120 segundos, con EXE idéntico y tarjetas aisladas: llegó al diálogo japonés de creación de datos y esperó entrada. Terminó por el límite de prueba (código -1), sin destino ausente ni excepción de ejecución registrada. Última muestra: 672 VSync y 833 DMA; no son FPS medidos. Sin pulsaciones, no se ejercitó el callback de salida corregido.
- Resultado: `reports/exit_callbacks_result.json`; captura y dos muestras CDB en `reports/runs/exit_callbacks_20261104/`. No hubo guardados creados ni validación de carga. Fluidez audiovisual pendiente; las muestras CDB no establecen una causa definitiva.
- El usuario no está disponible para pruebas físicas. El backend actual solo lee mandos; no tiene reproducción automática de entradas. Las pruebas sin intervención no certifican navegación, guardado/carga ni gameplay.

## Verificación de callbacks conservados — 2026-11-04

Esta sección prevalece sobre los bloqueos históricos descritos debajo. Sesión limitada a comprobar la familia de aproximadamente 75 callbacks; no se modificó código ni se regeneró o recompiló el juego.

- Los 75 callbacks de acción de `main.action_callbacks.csv` tienen binding en `flow_bindings.inc` y definición C++ en `generated/main_flow`. También se comprobaron las 80 filas actuales de `main.state_callbacks.csv`; todas tienen binding y definición. El informe anterior contaba 79 handlers de estado: no usar ese número como inventario actual.
- La compilación y el self-check ya constan correctos en `reports/vif_transition_build_actions.log` y `reports/vif_transition_selfcheck_actions.log`. No se repitieron pruebas sin cambios.
- El SHA-256 del EXE actual es `3a478ca5b098147d59e80e021d9e25c1b2b58166b3bedb87dec7639bb09a7ab3`, idéntico al ejecutado en `reports/runs/20261104_165151_505/launch.json`.
- Esa ejecución integrada terminó con `[guest-branch:missing-target]`: JALR desde `0x149844` a `0x2347e0`. Por tanto, la cobertura de los 75 callbacks está conservada, pero el recorrido de interfaz sigue fallando. No hay menú ni gameplay validados.
- `0x2347e0` no está en los bindings adicionales de flow, aunque aparece en registros generados anteriores de `main` y `main_ghidra`. La presencia en esos archivos no demuestra instalación efectiva en runtime; el registro de ejecución demuestra su ausencia durante ese salto.
- Siguiente bloque: revisar en conjunto los callbacks de salida registrados por `0x1487a0` y su instalación efectiva. El análisis Ghidra ya guardado en `reports/ghidra_exit_callback_refs.log` muestra que `0x234840` pasa `0x2347d0` en a0 y `0x2347e0` en a1. Reutilizar esa evidencia; no recuperar únicamente una dirección ni repetir el análisis general.

Comprobación de esta sesión: `reports/callback_session_verification.json`. No se lanzó una partida nueva ni se tocaron `mc0`/`mc1`. Persistencia, fluidez audiovisual y juego completo siguen sin validación. La traducción queda fuera de alcance; no es condición de entrega del port japonés.

## Historial: circuito audiovisual japonés

El bloqueo de colas audiovisuales se superó mediante SPU2 real (kzspu2/PCSX2 fijados en native/vendor/audio/sources.json), DMA/IRQ originales y espera efectiva del trabajador RPC de MUS. Dos validaciones integradas registraron señales reales al semáforo 8 y RPC inversas completadas, 150 fotogramas MPEG, 137 IRQ SPU2, DMA63/278 y cero desbordamientos del PCM de salida. El menú NO se alcanzó. Último bloqueo: salto calculado 0x157384 → 0x15738c, destino ausente del mapa recompilado. No hubo excepción nativa. No debe confundirse este bloqueo de cobertura de código con el antiguo atasco de audio.

Informe y diff: reports/audio_circuit_result.json y reports/audio_circuit_changes.patch. Captura final: reports/audio_circuit_validation2_frame.png (negro de vídeo/transición, no escena jugable). Respaldo: backups/audio_circuit_before.zip. Componentes nuevos GPL-3.0+: conservar licencias y fuentes al distribuir un binario enlazado.

## Evidencia histórica anterior

- ISO original conservada. Se extrajeron y verificaron 128 archivos.
- PS2Recomp compilado con MSVC; revisión upstream e5636981a1c9de368f6b71e819c3dc188dfedbf4.
- Ghidra 12.1.4, Java 21 y EmotionEngine Reloaded analizan el R5900. El mapa del ELF principal contiene 7508 rangos. Generación C++: 0 errores y 190 advertencias; no equivale a corrección semántica demostrada.
- build/tools/ps2xRuntime/BombermanLand3.exe se compiló y ejecutó. Inicializa ventana, gráficos, audio y kernel. Servicios SDK conectados: SIF/RPC, disco, mandos y tarjetas de memoria.
- Los registros confirman carga de diez IRX originales y de los seis índices DIG. Se corrigieron el retorno de cambios de máscara IRQ, ReferSemaStatus y el estado independiente de cuatro slots multitap. La prueba nativa de estas rutas pasa.
- Se alcanzaron catorce DMA gráficas tras corregir la continuación de imágenes VIF DIRECT. Una prueba reproduce IMAGE, un comando VIF intermedio y GS FINISH sin perder bytes. El bloqueo actual está en el suministro MPEG del vídeo inicial; se está conectando IPU DMA con FFmpeg. No se ha observado el menú ni gameplay. Los contadores GIF/GS antiguos no incluyen todos los paquetes que pasan por el frontend gráfico.
- Los 21 overlays MWo3 se analizaron sin cambiar sus bytes originales y se recompilaron con 0 errores y 424 advertencias. BATTLES: 0 errores y 804 advertencias. Los bancos se integran por cabeceras reales en RAM; falta validar ejecución de cada escena.
- Se descomprimieron los seis DIG: 2496 bloques y 843554816 bytes. Se recuperaron 187 tablas con 12415 entradas de mensajes indexados y fuentes locales. Todas las tablas reconstruyen los bytes originales exactamente. Cinco pruebas del codec, índices, fuentes y tablas pasan. La selección de fuente y las órdenes del renderer aún requieren validación en pantalla.
- Traducción: borrador español de 197 mensajes de MSG.MGC, sin integración. Las 12415 entradas principales todavía no están traducidas. Tampoco están traducidos los gráficos con texto. No existe una traducción completa.

## Naturaleza del ejecutable

El código EE analizado se compila como C++/x64. El runtime PS2Recomp todavía contiene emulación interna de IOP y VU y servicios de compatibilidad del hardware. No necesita instalar PCSX2 ni una BIOS externa, pero no equivale a reescribir todos los subsistemas como un juego de PC convencional.

## Desarrollo

Desde la carpeta del proyecto, con los originales extraídos disponibles:

```powershell
python native/prepare_native.py
& ./native/build/tools/ps2xRecomp/ps2_recomp.exe ./native/main.native.toml
python native/prepare_sdk_bindings.py
python native/prepare_code_banks.py
& ./native/build_runtime.cmd game
& ./native/build/tools/ps2xRuntime/BombermanLand3.exe ./work/original/SLPM_626.43
```

BL3_TRACE=1 activa contadores y PC. BL3_CAPTURE acepta una ruta PNG para exportar la textura del framebuffer cada 60 cuadros. Cerrar el proceso propio antes de reconstruir.

Las generaciones antiguas main.probe.toml y generated/main contienen errores por confundir datos con instrucciones y no se usan. assess_probe.py corresponde a esa prueba inicial y no certifica el port actual.

## Condición para entregar

Menú visible, controles, partida real, cambios de escenas y minijuegos, audio, guardado y carga deben probarse. La traducción queda fuera del alcance actual. Hasta validar el juego japonés, game_playable permanece falso y no hay paquete de distribución.

Herramientas: https://github.com/ran-j/PS2Recomp y https://github.com/chaoticgd/ghidra-emotionengine-reloaded. sceCdDiskReady se contrastó con ps2sdk: https://github.com/ps2dev/ps2sdk/blob/master/ee/rpc/cdvd/src/libcdvd.c


### Trabajo sin interrumpir otros juegos

BL3_BACKGROUND=1 crea la ventana oculta, sin solicitar foco y con el audio propio silenciado. Las ejecuciones de diagnóstico deben usar esa variable y prioridad BelowNormal. No abrir el ejecutable manualmente durante las pruebas del usuario.

Se localizó una reserva fallida: el juego solicita 0x1b12700 bytes desde 0x49d900 y EndOfHeap devolvía 0x1f00000, insuficiente. La adaptación del juego informa 0x1fc0000 y separa el área auxiliar nativa 0x1fc0000..0x1fd0000. Pendiente observar el siguiente punto de arranque; todavía no hay partida jugable.

Traducción: modelo local disponible, limitado a CPU y dos hilos para dejar la GPU libre. Muestra de 20 fragmentos generó resultados incorrectos en fragmentos aislados. No integrar estos borradores sin revisión.

La ejecución oculta posterior ya muestra el logo animado de Hudson. Las tablas antes dañadas ahora usan direcciones válidas (por ejemplo 0x7ef100), sin salto nulo observado. La secuencia MPEG elemental necesita un final propio, porque no usa el EOF de CD/PSS del runtime. Se añadió esa distinción y la adaptación IsEnd de este ELF; pendiente verificar la transición al menú.

Diagnóstico de la pausa en vídeo: lector MPEG sin bloques disponibles, productor aún activo y su hilo esperando liberación de búferes. El callback NoData devolvía cero; el adaptador mantenía al hilo principal esperando y evitaba que ejecutase los consumidores del juego. Se cambió ese caso para devolver cero al motor y permitir que atienda sus colas antes del próximo intento. Pendiente nueva ejecución oculta. DSI separado en work/movies/NGC_0: vídeo MPEG 2.844.480 bytes y audio 274.448 bytes; originales intactos.

Última ejecución oculta (límite 120 segundos): terminó sin salto nulo registrado, alcanzó 557 VSync y 599 DMA. La captura sigue mostrando Hudson; menú y partida no demostrados. Contadores GIF/GS siguen en cero. No se debe afirmar que el problema completo del vídeo esté resuelto por el aumento de DMA. La ejecución ya terminó.

Las pruebas ocultas mantienen el motor de audio activo y solo silencian su volumen local (SetMasterVolume de raylib). Esto conserva el reloj y los callbacks del sonido. La ejecución normal conserva volumen y audio original.


### Recuperación de cobertura MIPS — 2026-11-03

Esta actualización sustituye los bloqueos históricos anteriores: se recuperaron 15 cuerpos de switch (152 casos) y 87 thunks originales referenciados, usando entradas internas existentes de ps2xRecomp. Se registraron 386 entradas; 144 destinos directos revisados están presentes. Compilación incremental correcta, sin regenerar main completo ni overlays.

Dos validaciones integradas con la ISO japonesa original. La segunda agotó el límite de 120 segundos sin destinos ausentes ni parada por acceso inválido. Procesó 150 imágenes MPEG y presenta una pantalla real japonesa: aviso de DUALSHOCK 2 desconectado, puerto 1, pulsar círculo. El menú y gameplay NO están demostrados. Última muestra PC/RA 0x12ef70, VBlank 916. Los contadores GIF/GS a cero no representan toda la presentación.

Pendiente: investigar de forma dirigida inicialización/estado/lectura del mando y la condición original que mantiene el aviso. No se modificaron controles en esta intervención. Evidencia y límites: reports/mips_flow_result.json y reports/mips_flow_validation2_frame.png. Respaldos verificables: backups/mips_flow_before.zip y backups/mips_flow_after.zip. No repetir generaciones sobre generated/main_flow sin ejecutar tools/integrate_flow_generation.py posteriormente (prefijos exclusivos y bindings).


### DualSense USB — 2026-11-03

Dispositivo real Sony VID_054C/PID_0CE6, Port_#0002.Hub_#0002; raylib lo detecta como Wireless Controller, índice 0. Se reutiliza raylib/GLFW sin nueva dependencia. PSPadBackend toma muestras en el hilo de presentación y EE lee una copia sincronizada. Estado de conexión físico, tabla digital/analógica y paquetes de presión corregidos. El juego exige 0x79 en 0x12d438/0x12d440; antes el stub enviaba 0x73 incluso después de activar presión.

Compilación incremental y comprobación existente --test-interrupts (ampliada para contratos de mando) correctas. Dos ejecuciones con ISO japonesa original, sin pulsaciones sintéticas. En la segunda se registraron círculo físico en raylib y EE: mode=0x79 buttons=0xdfff circle=1. El aviso ya no es la pantalla final; el juego se detiene en JALR 0x149794 hacia destino ausente 0x2347d0. No se demostró menú ni navegación. El usuario informa falta de respuesta y audio repetitivo; no se estableció una causa de audio independiente. No declarar jugable.

Evidencia: reports/dualsense_result.json. Respaldos conservados y verificados: backups/dualsense_before.zip, backups/dualsense_after.zip, backups/dualsense_validated.zip. Desconexión/reconexión implementada pero no probada físicamente. Pendiente recuperar el callback MIPS ausente antes de validar navegación.


### Recuperación integral y lanzador vigente — 2026-11-03

Entrada principal: Lanzar Bomberman Land 3.cmd, con acceso directo de escritorio; README.md identifica las rutas vigentes. Eliminada la selección automática de data/disc.bl3: el lanzador usa originales absolutos y el EXE los busca también al abrirse directamente. ISO SHA-256 original verificado. EXE validado SHA-256 64224b86b410f9741c592aebda4abbcc92009a12da3d88c1ad81501a59277e0d. Cada lanzamiento guarda su identidad y rutas.

Recuperados 37 wrappers originales de tres instrucciones con referencias Ghidra, incluido 0x2347d0; 423 entradas registradas, 181 transferencias directas comprobadas sin destinos ausentes. Compilación incremental correcta. Una ejecución visible desde el CMD vigente, límite 300 segundos: 150 imágenes MPEG, DualSense conectado, ninguna pulsación física registrada ni nuevo destino ausente. Fotograma final negro. NO se demostró ejecución del callback 0x2347d0, menú, navegación ni actividad. No afirmar que el arranque completo está arreglado. La repetición de audio no queda explicada únicamente por el antiguo destino MIPS; no se modificaron subsistemas de audio/MPEG.

Se archivaron main.probe.toml y assess_probe.py con copia verificada; no se borró código, recursos ni generaciones antiguas. Duplicados comprobados por hash conservados según contexto. Informe consolidado: reports/startup_integral_result.json.

### Ritmo y presentación — 2026-12-12 (tarde)

- **Aceleración en menús corregida** (`EeScheduler.cpp`): el VBlank siguiente se programaba a la hora
  del anterior + 16,7 ms aunque el juego fuera atrasado, así que tras una escena lenta los VBlank
  perdidos se recuperaban seguidos (hasta 337 VSync en ~2 s). Ahora, si el atraso supera un periodo,
  el reloj se reancla en la hora actual. Medida: `reports/runs/title2_20261212_083044` (antes, 148
  ventanas >60/s) frente a `reports/runs/pace_20261212_105958` (máx. 153 por ventana de 120 presentes).
- **Imagen**: la textura de presentación usa filtrado bilineal (`BL3_PRESENT_NEAREST` recupera el
  escalado por vecino más cercano).
- EXE `B1B3D4FB6418C1E6CD928A079902956372C4D4C2A8E465FEA55D2DECDC5613B2`; `--test-interrupts` = 0.
- Pendiente: pantalla negra al entrar en un minijuego (`reports/runs/20261212_103339_592`, sin
  traza; falta saber qué minijuego) y velocidad de las escenas 3D (~42–44 VSync/s).
- **Minijuegos**: la Battle Game del menú llama a `LoadExecPS2("cdrom0:\BATTLES.ELF;1", 6 args)`
  (0x14bd8c → 0x108ce0); el runtime no implementa la syscall 6 y queda en negro
  (`reports/runs/battle2_20261212_110737`). Arrancado directamente, BATTLES.ELF se queda en
  pc=0x1cbf8c tras 2 paquetes GIF (`reports/runs/battles_direct_111430`). La pantalla negra del
  minijuego de la historia no pasó por `LoadExecPS2`; el sondeo `[native:probe]`/`[native:thread]`
  queda activo cada ~10 s sin `BL3_TRACE` para capturarla. EXE `F33F31EC…6ED3`.

## 13-12-2026 · Tirones en zonas grandes (vestíbulo del hotel / Red Zone)

**Antes** (EXE `D4218B…C06E`, partida del usuario `reports/runs/20261213_213828_696`): habitación y vestíbulo ~60 VSync/s, Red Zone 37–46.

**Causas medidas:**
1. **Reloj del juego:** cada VBlank con más de 2 ms de retraso reiniciaba el reloj y el juego perdía ese tiempo para siempre. Con carga o con la imprecisión del temporizador bajaba a ~40 VSync/s aunque la CPU estuviera libre un 30 %. Corrección en `EeScheduler.cpp`: recupera hasta dos periodos de retraso y solo reinicia tras una pausa larga, sin ráfagas ni aceleración. En la habitación del hotel, con trazas, la mediana sube de 40 a 57,5 y ningún segundo pasa de 63.
2. **VU1:** en el vestíbulo grande el juego pide ~1,35 millones de instrucciones VU1 por fotograma (35 M/s a 16 ns cada una); ese es el cuello. La GPU a 4x no pesa (SSAA 1: 27–28 frente a SSAA 4: 26). El hilo separado de la VU1 (`BL3_VU_WORKER`) sube de 18 a 26 VSync/s en el mismo sitio. `tools/launch_game.ps1` lo activa por defecto (`-NoVuWorker` lo desactiva; `-Perf` activa la medición por segundo).

**Otros cambios:**
- `BL3_CAPTURE` ya no necesita `BL3_TRACE`, así se puede medir sin trazas.
- Ejecuciones del recorrido: `reports/runs/nav_check_20261213_2223*` y `nav_check_20261213_222848`.

**Pendiente:** el vestíbulo grande sigue en ~26. Siguiente paso: los bloques estáticos del AOT de la VU1 (`backups/pending_patches/aot_fast.patch`; estimación del 15–25 %, con modo de verificación `BL3_VU_AOT_VERIFY=1`). Hay que aplicarlo, regenerar el `.inc`, comprobar cero diferencias y medir en el mismo recorrido.

EXE `16040E08…ADE9`: `--test-interrupts` = 0 y `-ValidateOnly` correcto.

## 14-12-2026 · VU1 con bloques estáticos y límite real en zonas grandes

- **Bloques estáticos de la VU1** (`backups/pending_patches/aot_fast.patch` aplicado; `BL3_VU_AOT_STATIC=1`, activado por defecto desde `tools/launch_game.ps1`, se desactiva con `-NoVuAotStatic`). El `.inc` regenerado tiene 335 bloques que cubren 1792 de 1952 pares (traducción local, no se publica).
- **Verificación:** `BL3_VU_AOT_VERIFY=1` en el recorrido habitación → ascensor → vestíbulo 1F: 4,7 M ejecuciones de la VU1, 0 diferencias (`reports/runs/nav_check_20261214_004517`).
- **Medición, mismo recorrido:** ns/par 18–19 → 14,6; pares/s 30–31 M → 38–39 M (`nav_check_20261214_005038` frente a `004800`).
- **Corrección de la medición anterior:** la ruta por tiempo (`route.sh`) no llegaba siempre al mismo sitio; la tabla de suavizado que mezclaba pasillos y vestíbulo no era válida.
- **Ruta reproducible en tiempo de juego:** `BL3_INPUT_SCRIPT=<archivo>` (líneas `<botones hex> <VSync del juego>`, en `native/game_main.cpp`). Ejecutor: `tools/run_input_script.py <etiqueta> <guion> <segundos>`; guiones `tools/lobby_route.script` (vestíbulo 1F) y `tools/elevator_hall_route.script` (ascensores 2F). Usa una copia de los guardados.
- **Medición con la ruta exacta** (VSync/s del juego):
  - Vestíbulo 1F: 22 con 1x, 2x y 4x. FINISH 3–5 ms por cuadro: la GPU no limita. El hilo de la VU1 está ocupado ~76 % y el EE espera en `drain` todo el resto (el juego espera `CSR.FINISH` en 0x12edc0 tras lanzar cada cuadro). El límite es la VU1 (~2,9 M pares por cuadro a ~15 ns).
  - Zona de ascensores 2F: 60–65 con 2x y con 4x.
- **Suavizado:** el lanzador volvió a 4x por defecto el 14-12 (decisión del usuario, al no medirse ganancia con 2x). `-Ssaa 2` sigue disponible.
- **Diagnóstico nuevo:** `[vu-worker]` con `BL3_PERF=1` (hilo de la VU1 ocupado y espera del EE en `drain`); `[pgs:gpu]` con `BL3_PGS_TIMESTAMPS=1` (tiempo de GPU por etapa).
- EXE `6C376DF17C849D03A90B11051806FD5ACEE33A2A28FCF7C79C002228BFE7F68D`. `--test-interrupts` y `-ValidateOnly` correctos. Copias previas en `backups/before_aot_fast/`.

## 14-12-2026 · Perfil del hilo VU1 y reloj tras cuadros pesados

- **Perfil por instrucción** (30 000 muestras del hilo VU1 en el vestíbulo, `ripsample.py`): parado 20 %, bloques estáticos ~35 % repartidos sin un punto caliente, `commitReadyPipelines` 7,6 %, `processVIF1Data` 5,6 %, espera de la GPU en FINISH 5,2 %, `execLower` 2,5 %, `commitFlagPipeline` 2 %. Unas 16 000 ejecuciones VU1 por cuadro de ~230 pares.
- **Funciones auxiliares en línea y escrituras de 16 bytes** (`ps2_vu1_aot.h`: `normalize1`, `pushFlag`, `queueClip`, `queueVi`, `recordViBranch`, `writeLanes`; el generador y la traducción local usan los nombres nuevos). Verificado con `BL3_VU_AOT_VERIFY=1`: 24,2 M ejecuciones, 0 diferencias. Sin ganancia medible (14,7–15,2 ns/par): el coste no estaba en las llamadas.
- **Reloj:** tras un retraso de más de dos periodos, la VSync re-anclada vence al momento (`hostBase = now - periodo`) en vez de dormir otro periodo; se recupera como mucho una VSync por retraso. Vestíbulo 20,5 → 22,4 VSync/s (misma ruta fija); zona de ascensores 60,1 VSync/s exactos (sin aceleración).
- Siguiente paso de rendimiento: temporización por bloque en la traducción estática (ciclo como desplazamiento constante, confirmaciones de tuberías resueltas al generar), que es lo que puede bajar el coste por par de forma sustancial.
- EXE `5DC6642AAB0D11CB5D00994DF3EB49A976DF875C93BE8C1CB6AD04DA5DF84715`. `--test-interrupts` y `-ValidateOnly` correctos. Copias previas en `backups/before_vu_inline/`.

## 14-12-2026 · VU1: temporización por bloque, flags traducidos y cargas ILW resueltas en el bloque

Medido en la ruta fija del vestíbulo (`tools/lobby_route.script`, SSAA 4x, hilo VU1, bloques estáticos):

| Paso | VSync/s | ns/par VU1 |
|---|---|---|
| Antes (reloj tras cuadros pesados) | 22,05 | 15,1 |
| Temporización por bloque (ciclo = base + desplazamiento; PC/ciclos/contador solo en salidas) | 22,4 | 14,8 |
| FC*/FS*/FM* y MTIR/MFIR traducidos; vaciado de colas al final por saltos | 25,6 | 13,2 |
| Escrituras VI de ILW (latencia 4) aplicadas dentro del bloque con la misma comprobación de secuencia | 27,6 | 11,9 |

- `BL3_VU_AOT_VERIFY=1`: 23,8 M ejecuciones, 0 diferencias en cada paso. La referencia del verificador sigue avanzando ciclo a ciclo en `flushPipelines`, así que el salto también queda comprobado.
- Un primer intento de la última mejora dio diferencias (un bloque que termina en salto no aplicaba el valor pendiente en el ciclo del salto); corregido limitando la resolución en bloque a los ciclos anteriores al salto.
- Zona de ascensores: 59,98 VSync/s (máx. 60,8 por ventana), sin aceleración.
- EXE `F3B068AFEB8E3470E9BBF5FF03C4E2364293ED27EDA8EA4E3024B9E8E914D4CE`; `--test-interrupts` y `-ValidateOnly` correctos.
- Lo que más pesa ahora en el hilo VU1: `commitReadyPipelines` (otras colas), `processVIF1Data`, la espera de la fence de FINISH dentro de `a_d_FINISH` y el coste fijo por ejecución (~185 000 ejecuciones/s).
- Copias previas en `backups/before_block_timing/`.

## 14-12-2026 · VIF1: desempaquetado rápido y redondeo de la VU1 sin la CRT

- **Perfil del vestíbulo** (hilo de la VU1): la VU1 ocupa ~60 %, el procesado VIF1 propio ~10 %, el GS ~6 %, la espera FINISH ~7 % y la espera de trabajo ~17 %. El hilo del juego espera el 85 % en la lectura de `CSR.FINISH` (`0x12001000`, función `0x12ebf0`), que es legítima: el camino crítico es el trabajo VU1+GS de cada cuadro.
- **UNPACK rápido** (`ps2_vif1_interpreter.cpp`): sin máscara y con CL ≥ WL, cada vector escrito toma su vector de origen y todos los campos salen del dato. `BL3_VIF_SLOW_UNPACK=1` fuerza el bucle general. `BL3_VIF_UNPACK_VERIFY=1` ejecuta ambos y compara la memoria VU1 y ROW: 43,25 M comandos, 0 diferencias (`script_vifverify_20261214_150447`).
- **Redondeo** (`ps2_vu1_core.cpp`): con `BL3_VU_AOT_STATIC=1` solo se cambian los bits RC de MXCSR en lugar de `fegetround`/`fesetround`. Verificación AOT: 24,9 M ejecuciones, 0 diferencias (`script_mxverify_20261214_153025`).
- **Medidas** (mismas condiciones, con otro juego abierto en el PC, por eso las cifras son más bajas que las de la mañana): UNPACK lento 24,3 VSync/s, rápido 25,0–26,0; con el redondeo, 26,7.
- EXE `1040459689DF5C2B78D3729DEF721ACF36F45878F5F403B4C9A948A6F54CA549`. `--test-interrupts` y `launch_game.ps1 -ValidateOnly` correctos. Parche regenerado.

## 14-12-2026 · Traductor VU1: primeras pruebas por bloque

- **Medida nueva:** `[vu1-tcyc] tcyc/pair` (con `BL3_PERF=1`) da los ciclos de CPU que el hilo de la VU1 ejecuta realmente por par (QueryThreadCycleTime). No la inflan otros procesos, a diferencia de ns/pair; con Roblox abierto ns/pair variaba entre 13,5 y 19,6 en la misma ruta.
- **Descartado: escrituras del scoreboard al salir del bloque.** Verificado sin diferencias (24,2 M ejecuciones), pero más lento: 78 frente a 61 tcyc/pair en A/B alternado. Copia en `backups/before_score_defer/ps2_vu1_core.with_defer_tcyc.cpp`.
- **Aplicado: salidas fuera de línea.** La sincronización entre pares (commit de colas y avance de XGKICK) pasa a `Vu1Aot::blockSync` (noinline) y la salida por parada se emite una vez por bloque (`goto stopped` con `switch`). Verificado con `BL3_VU_AOT_VERIFY=1`: 23,66 M ejecuciones, 0 diferencias. A/B alternado: 60,7/61,4 tcyc/pair antes, 60,5/55,8 después.
- **Perfil por instrucción** (bloque 0x19d0, el más caliente): unos 425 bytes de código máquina por par VU (≈90 instrucciones), casi todo cargas y escrituras en el estado de la VU (`vi`, secuencia de escrituras, entradas de la cola de flags de CLIP). `commitReadyPipelines` + `commitFlagPipeline` suman ~7,5 % del hilo.
- **Siguiente:** bajar las instrucciones por par: registros VF/VI y ACC en variables locales dentro del bloque, flags de CLIP y cola de VI resueltas al traducir.
- EXE `cb8f892a0e1dd86fc926eec6213333a3d232fac960535b2b57aff5abcdc8aff5`; `--test-interrupts` y `launch_game.ps1 -ValidateOnly` correctos.

## 14-12-2026 · Corregido: personajes deformados (VF0 en la traducción de la VU1)

- **Síntoma:** Bomberman y los NPC cercanos salían con vértices disparados en el vestíbulo y en Red Zone, desde el paso "FC*/FS*/FM* y MTIR/MFIR traducidos" (capturas buenas hasta `script_bt_20261214_121337`, rotas desde `script_bt2_20261214_123848`).
- **Causa demostrada:** el intérprete restaura VF0=(0,0,0,1) y VI0=0 tras cada par; la traducción solo lo hacía si el par escribía el registro 0 según las usages, que descartan las escrituras al registro 0. El microcódigo usa operaciones con destino VF0 solo para flags (p. ej. `SUB.xyzw vf00` + `FMAND`). Mientras FMAND/FCAND pasaban por `lowerGeneric`, su restauración ocultaba el fallo; al traducirlas, VF0 quedó con basura. Bisección: intérprete puro bien, traducción sin bloques estáticos mal, traducción con FC*/FS*/FM* al intérprete bien.
- **Corrección:** `writeAotTranslation` decide la restauración por la codificación (destino fd/ft = 0 en la parte superior; campo ft/it = 0 en la inferior).
- **Por qué la verificación no lo vio:** `BL3_VU_AOT_VERIFY=1` compara bloques estáticos contra la traducción por pares, que comparten los helpers. Nuevo `BL3_VU_AOT_VERIFY=2`: la referencia ejecuta el intérprete. Con la traducción rota: 2.094.778 diferencias en 20,05 M ejecuciones; corregida: 0 en 19,46 M (`script_v2fx_20261214_220309`).
- EXE `0bd27613cac6169a867425ed84eec4dc49eb0829ca9cc7bbf9e7ea29e1c8881f`; `--test-interrupts` y `-ValidateOnly` correctos. Vestíbulo (con Roblox abierto): 22,3 VSync/s, 63 tcyc/pair.

## 15-12-2026 · VU1: dos pruebas más

- Escrituras del scoreboard al salir del bloque (con salidas fuera de línea): correcto (`BL3_VU_AOT_VERIFY=2`, 17,3 M ejecuciones, 0 diferencias) pero más lento, 69-72 frente a 57,5 tcyc/pair. Descartado.
- Comprobación de parada solo en los pares que pueden pedirla (genérico, colas de flags/CLIP/VI) y tras `blockSync`: correcto (19,5 M ejecuciones, 0 diferencias; personaje bien), rendimiento igual dentro del ruido (57,0/59,2 frente a 57,0/65,7 tcyc/pair). Se conserva.
- Medido: `commitReadyPipelines` se llama ~4,7 M veces/s, casi siempre por escrituras VI con retardo (ILW) que cruzan el final del bloque. Siguiente candidato: confirmarlas dentro del hueco de retardo del salto.
- `[vu1-tcyc]` muestra además `commits=` y `hits=` por cola.

## 15-12-2026 · Hilo de la VU1: espera de FINISH y envío anticipado a la GPU

- **Perfil por hilos (vestíbulo 1F, ruta fija):** el hilo principal del EE pasa casi todo el tiempo esperando. El hilo de la VU1 está ocupado ~87 %; de su tiempo, un 28–38 % es la espera de la fence de FINISH (`on_finish` → `waitForFinish`) y el resto emulación de VU1 y VIF1. Con `BL3_GS_PERF=1` y 4x, FINISH espera ~47 ms por cuadro del juego (un FINISH cada 2 VSync); el sombreado de la GPU es ~20 ms por presentación.
- **Envío anticipado (`BL3_PGS_EARLY_FLUSH_US`):** llama a `gs.flush()` cada N µs de GIF para que la GPU empiece antes. Medido en la misma ruta: 0 → 24,95/24,96 VSync/s; 2 ms → 21,3; 8 ms → 23,7/23,5; 16 ms → 23,9/23,9. Siempre peor y con más ciclos de CPU por par VU1 (55 → 59–66 tcyc/par): la GPU trabajando en paralelo ralentiza la CPU (portátil, potencia compartida). Queda desactivado por defecto.
- **Suavizado medido otra vez con la ruta fija:** 1x 25,1; 2x 24,9; 4x 23,8 VSync/s. El 4x cuesta ~5 %; se mantiene.
- EXE `5892c2c4127cea2fca4cc2a6b69d524a9516c5f6d1dc7b0f0e90ac9b0a6d6b39`; `--test-interrupts` y `-ValidateOnly` correctos.

## 15-12-2026 · Hilo de comandos GS (`BL3_GS_THREAD=1`, desactivado)

- Corrección de la medida anterior: los ~47 ms por FINISH venían de `BL3_PGS_TIMESTAMPS`. Sin él, FINISH espera ~2,9 ms (1x) y ~5 ms (4x) por cuadro. Reparto de un cuadro del vestíbulo (~82 ms): VU1 ~54 ms, CPU de paraLLEl-GS ~11 ms, FINISH ~5 ms, todo en el hilo de la VU1.
- Nuevo hilo de comandos GS en `gs_parallel_backend.cpp`: paquetes GIF, registros e IMAGE van a una cola ordenada; `PS2Memory::gsQueueDrain` (puntero `g_gsRasterQueueDrain`) la vacía en lecturas/escrituras de CSR, GS→host, `sceGsSyncPath`, acceso HLE directo y presentación; los métodos del backend que leen estado también.
- Medido en la misma ruta, mismo EXE: desactivado 24,33/24,85 VSync/s, activado 21,38/22,79. La imagen es correcta, pero el hilo de la VU1 pierde velocidad (57 → 63–65 ciclos por par) cuando hay más hilos ocupados. Igual que el envío anticipado: en este equipo el límite es la velocidad de un solo hilo, no la falta de paralelismo. Queda desactivado.
- Conclusión: la mejora pendiente es bajar el coste por instrucción de la VU1 (traductor con registros en locales y tiempos resueltos al traducir).

## 15-12-2026 · Traductor VU1: mediciones previas a la reescritura

- Equipo: AMD Ryzen 7 5800X (8 núcleos iguales, SMT), no un portátil. La pérdida de velocidad del hilo de la VU1 con más hilos activos no se explica por núcleos de eficiencia.
- Fijar el hilo de la VU1 a un núcleo (afinidad externa, sin recompilar): 24,30/24,04 → 24,55/24,29 VSync/s (~1 %). Con el hilo GS activo y el EE en otro núcleo: 23,07/22,77, sigue siendo peor.
- Operandos FMAC que ya llegan normalizados dentro del bloque: 20 % en total y 10 % en los bloques calientes; saltar la normalización no compensa.
- Quitar el scoreboard de los bloques (solo como medida, no válido) hunde el juego a 8,5 VSync/s: los bloques dejan de poder comprobar sus esperas de entrada y caen al intérprete.
- El coste está repartido: cálculo de cada operación, contabilidad por par (ciclo, comprobación de commits, scoreboard, secuencias) y colas de flags/VI. No hay una parte que por sí sola dé más de un 5–10 %. El cambio de fondo sigue siendo un traductor que resuelva tiempos y colas al traducir y mantenga los registros en la CPU.
- EXE `9969e8f12b06de17…` (mismas fuentes que `dc7d57dd…`); `--test-interrupts` y `-ValidateOnly` correctos.

## 15-12-2026 · Colas de la VU1: camino rápido descartado

- Perfil actual del hilo de la VU1 (vestíbulo): bloques 31 %, espera/sistema 25 %, intérprete 9 %, colas (`commitReadyPipelines` + `commitFlagPipeline`) 10 %, VIF1 5 %, GS 4 %.
- Probado un camino rápido en `commitReadyPipelines` para cuando solo vence la cola de VI (la ILW que arrastra cada bucle): 17,5 M ejecuciones idénticas al intérprete e imagen correcta, pero sin ganancia (24,02/23,83 frente a 24,31 VSync/s). Revertido; copia en `backups/before_commit_fast/`.
- Dos ejecuciones de la tanda anterior se cerraron al arrancar en ambos ejecutables mientras Roblox usaba la GPU; no se repitió en la tanda siguiente.

## 15-12-2026 · FINISH sin espera de GPU y reparto de tiempo por hilos

- Muestreo de pilas de todos los hilos en el vestíbulo (ruta fija):
  - Hilo EE: 86 % bloqueado en `vuWorkerDrain` desde `Load64(0x12001000)` (CSR) en `FUN_0012ebf0`. El juego borra FINISH, envía el cuadro y sondea `CSR & 2` en bucle (0x12edbc–0x12edd0). Es la secuencia original: el EE no solapa su cuadro con el VU1/GS por diseño del juego. **[Corregido el 23-12-2026: sí lo solapa; véase "Interrupción de fin de DMA VIF1".]** Solo calcula el 13–14 % del tiempo.
  - Hilo VU1: ~72 % ejecutando; 14 % esperando trabajo; ~8 % dentro del driver de Vulkan bajo `a_d_FINISH` (espera de GPU).
- Cambio: `on_finish` ya no espera a que la GPU termine; hace `gs.flush()` (envío en orden) y activa CSR.FINISH en el mismo punto del flujo de comandos, como los renderizadores hardware de PCSX2. Las lecturas de VRAM (`map_vram_read`, LOCAL->HOST) se sincronizan solas y el scanout va detrás en la misma cola. `BL3_FINISH_WAIT_GPU=1` restaura la espera.
- A/B mismo EXE (`fc1453325212c4f7`), solo cambia la variable: con espera 23,50 / 22,75 VSync/s; sin espera 23,78 / 25,98 (+7 % de media). Imagen del vestíbulo correcta en ambos.
- `--test-interrupts` y `launch_game.ps1 -ValidateOnly` correctos. Copia anterior en `backups/before_finish_nowait/`.

## 15-12-2026 · Banco de repetición VU1 y compilación PGO

**Banco de repetición** (`src/lib/vu/ps2_vu_bench.cpp`, nuevo):
- `BL3_VU_REC=<archivo>` graba, `BL3_VU_REC_DELAY` segundos después del primer trabajo del hilo VU (200 por defecto), `BL3_VU_REC_JOBS` trabajos VIF1/PATH3 (60 por defecto). Guarda también el estado inicial: código y datos de VU1, registros VIF1, `VU1State`.
- `BL3_VU_BENCH=<archivo>` reproduce la grabación `BL3_VU_BENCH_ITERS` veces (8 por defecto), sin GPU. Calcula una huella de todos los paquetes GIF y del estado final, imprime `[vu-bench] … best_ms … hash … stable` y termina el proceso.
- La grabación del vestíbulo está en `work/pgo/lobby.vurec` (214 MB, ignorada por Git; contiene código del disco, uso local).
- Referencia: `best_ms` ≈ 2720 ms, huella `208307fb352acdb4`; la mejor pasada se repite con ±0,5 %.

**Probado con el banco y descartado** (misma huella, sin ganancia):
- Camino rápido de la cola VI en `commitReadyPipelines`: 2748–2762 ms frente a 2720 ms.
- `pipelinesPending` usando el siguiente ciclo de cada cola en vez de recorrerlas: dentro del ruido (2685–2740 frente a 2697–2807).

**PGO (optimización guiada por perfil de MSVC)**:
- Entrenamiento: banco de repetición más la ruta del vestíbulo (`tools/lobby_route.script`), con barridos de `pgosweep.exe` cada 2 minutos.
- Banco: 2345 ms frente a 2720 ms (−14 %), huella idéntica.
- Juego, mismo recorrido A/B: sin PGO 27,29 y 26,94 VSync/s; con PGO 30,14 y 30,54 (+12 %). Coste por par VU: 13,4 → 11,8 ns.
- Script: `tools/build_pgo.ps1` (compila, enlaza instrumentado en `work/pgo/instr`, entrena, enlaza con el perfil y deja el EXE en `native/build/tools/ps2xRuntime`; el anterior queda como `BombermanLand3.nopgo.exe`). `-SkipGameTraining` entrena solo con el banco.
- Tras cambiar código hay que volver a ejecutar el script: un perfil viejo solo cubre las funciones que no cambiaron.
- EXE instalado (PGO, generado con `tools/build_pgo.ps1`): `F3E45394C14F7EFF…8962`. Pasa `--test-interrupts` y `launch_game.ps1 -ValidateOnly`; la huella del banco es la misma (`208307fb352acdb4`).
- A/B final en el vestíbulo, `BombermanLand3.nopgo.exe` frente a la versión con PGO: 25,41 frente a 28,33 y 28,72 VSync/s. Una de las pasadas sin PGO (20,04) tuvo carga externa y no cuenta. La imagen del vestíbulo es correcta: `reports/runs/script_final_B2_20261215_140651/final.png`.

## 21-12-2026 · Cierre al cambiar de zona: callbacks del programa principal sin registrar

**Causa.** `0x1CDB60` (`native/generated/main_flow/recovered_001cdb60_0x1cdb60.cpp`) carga `0x1CDB10` con LUI/ADDIU en `0x1CDB9C` y lo pasa a la cola de eventos `0x130460`. La cola lo ejecuta con el JALR de `0x140098`. La función no estaba en `main_native/register_functions.cpp` ni en `flow_bindings.inc`, y el runtime terminaba con `missing-target`. Ocurrió en `20261213_120313_521` y `20261215_152334_176`.

**Cambio.** Doce cuerpos generados con `ps2_recomp` desde el ELF original y añadidos a `main_flow` (`entry_*`), `main.flow.csv` y `flow_bindings.inc` (21 direcciones, contando continuaciones). No se sustituye ninguna entrada anterior. El cuerpo de `0x1CDB10` es idéntico al de `native/generated/main/sub_001CDB10_0x1cdb10.cpp`.

| Destino | Lo carga | Riesgo antes del cambio |
|---|---|---|
| `0x1CDB10` | `0x1CDB9C` | Observado: dos cierres |
| `0x120048` | `0x1200C0` (lectura de `sscanf`) | Observado: un cierre (`20261213_120127_245`) |
| `0x1F3AA0` | `0x1F5204`, `0x1F707C` | Alto: módulo que usan los overlays A017, J059 y K0xx |
| `0x1F41B0`, `0x1F6E80` | `0x1F522C`, `0x1F7090` | Alto: mismo módulo |
| `0x1F1D30` | `0x1F1D10` | Alto: mismo módulo |
| `0x1FA650` | `0x1F9854` | Alto: mismo módulo. Ghidra cortaba la función en `0x1FA790`; termina en `0x1FAA50` |
| `0x1C4230` | `0x1C4480` | Medio: un solo uso |
| `0x142FE0` | JAL de `0x1367FC` | Medio: lo llama el overlay KART |
| `0x107774`, `0x1077A4`, `0x1077C8` | `switch` de `0x107758` (vídeo MPEG) | Medio: el caso 0 funciona; los casos 1 a 4 terminaban el juego |

**Pruebas nuevas.**
- `tools/audit_main_callbacks.py` y `tools/test_main_callbacks.py`: recorren JAL, J, constantes LUI/ADDIU, tablas de datos y `switch` del programa principal, más las referencias desde los overlays. Fallan si un destino no está registrado. Cubren 171 `switch`; quedan dos saltos por tabla de objeto sin clasificar (`0x1EF264`, `0x1EF348`). Informe en `reports/main_callbacks.json`.
- `BombermanLand3.exe --test-events`: ejecuta la cola original `0x140060` con `0x1CDB10` y comprueba sus tres llamadas y el retorno.

**Fuera del registro a propósito.** 34 callbacks del SDK de Sony (`SDK_UNREGISTERED` en la auditoría). El planificador, SIF y RPC consultan `hasFunction()` y omiten estos manejadores; registrarlos cambiaría el comportamiento actual. Ninguno ha aparecido como destino faltante.

**Sauna.** Sin reproducir. La nota del cierre es del 13-12 a las 12:57. Ese día hubo antes tres cierres: Bomber House (`0x3E2F90`, ya corregido), uno unos 20 s después de arrancar (`0x11FDC0` → `0x120048`) y otro a los 10 min (`0x140098` → `0x1CDB10`). El tercero es el candidato más probable. Falta entrar en la sauna con el EXE nuevo. Revisión del 23-12 (solo registros y código, sin abrir partidas): `0x1CDB10` es el dibujo de un efecto que se instala por personaje (`0x189A00` → `0x1CDBB0` → `0x1CDB60`) cuando su valor `+0x7DC` es mayor que cero; ese valor se suma a la altura, así que parece la profundidad al meterse en agua, lo que encaja con la sauna. Es una deducción: el registro no guarda el mapa. El destino está registrado en la PGO instalada y `--test-events` lo ejecuta con código 0.

**Sin verificar.** El cruce real a la siguiente zona y la sauna. La auditoría es estática: no ve destinos calculados de otra forma.

## 22-12-2026 · Overlays, Kart y Battle

**Entradas sin registrar en overlays.** `tools/audit_story_banks.py` cubre ahora constantes LUI/ADDIU, punteros en datos y KART, además de los `switch`. Encontró entradas ausentes en KART (71 casos de `switch`), BOMHOUSE (`0x3C31C0`, `0x3C9500`, `0x3D0BE0`) y MINIGAME (14). `tools/audit_fragment_exits.py` encontró 23 continuaciones del programa principal en las que un fragmento salía a una dirección sin registrar. Todo se añadió con `tools/add_missing_entries.py` desde los ELF originales: `native/bank_bindings.inc` (110 enlaces) y `native/flow_bindings.inc`. `installBankBindings()` solo rellena huecos vacíos y falla si hay conflicto.

- **Kart, comprobado jugando.** Antes la carrera se cerraba a los ~3 s con `source=0x3fb6b4 target=0x3fb6bc`. Con las entradas nuevas: 85 s de carrera, una vuelta completa, objetos y choques, sin cierre.

**Battle (`BATTLES.ELF`): cuelgue al empezar la partida.** Reproducible con menú → Battle → Normal. El juego se quedaba en la pantalla de carga, girando en el `memcpy` `0x295B48` (llamado desde `0x190030`).

- *Causa.* `BATTLES.ELF` coloca su pila en `0x01FF0000`–`0x02000000` (`SetupThread` en `0x100178`) y su `malloc` usa toda la RAM hasta ella. `PS2Runtime::excludeAsyncCallbackStacksAbove` ponía las pilas de los manejadores de interrupción justo debajo de `0x01FF0000`, encima del final de `/3d/bt_efcts.mrg` (cargado en `0x01F55000`–`0x01FEFFC0`). `RwStreamFindChunk` leía una cabecera corrupta de `slt000.anm`, saltaba a `0x26EA` en un archivo de `0x188` bytes y pedía copiar `0xFFFFDA9E` bytes.
- *Cambio.* Si el programa coloca su propia pila, las de los manejadores van a la RAM reservada al kernel (`0x80000`–`0x100000`), como en la consola. `EndOfHeap` de Battle (`0x2A0000`) devuelve `0x01FF0000`, y la memoria auxiliar del host va a `0x20000`–`0x80000` en vez de compartir el `malloc` del juego. El programa principal usa pila `-1` y no cambia.
- *Diagnóstico.* `BL3_BATTLE_IO_TRACE=1` registra las lecturas de archivo de Battle y se detiene en la primera copia mayor que la RAM.

**Battle: geometría 3D rota.** `PS2_PEXEW` intercambiaba las palabras por parejas (1,0,3,2). En el R5900 `PEXEW` intercambia solo las palabras 0 y 2. Las 12 rutinas de Battle que preparan las constantes de proyección de cada objeto la usan (42 veces); el programa principal, ninguna. `PEXEH` y `PROT3W` tenían errores del mismo tipo y también se corrigieron; ningún código del juego las usa. `--test-events` comprueba las tres.

**Compilación.** `ps2_runtime_macros.h` está en la cabecera precompilada: cambiarla recompila las ~770 unidades.

## 22-12-2026 (2) · Historia: zonas, minijuegos y motor VU1

**Mapas de la historia.** Los 166 mapas de todas las zonas se cargaron con el cargador del propio juego, sin cierres ni destinos ausentes. `2:31` y `3:21` se ven en negro con `warp` porque su única entrada en los datos del disco cae fuera del suelo y el jugador cae sin fin. Con el jugador sobre el suelo se ven bien. Ningún guion ni puerta encontrado lleva a ellos (`reports/agentes/mapas_negros.md`).

- *Diagnóstico.* La segunda línea de `BL3_INPUT_FILE` acepta `warp <id> <zona> <mapa> <entrada>` (petición de `0x1813A0`) y `mini <id> <tipo> <a> <b>` (petición de `0x181000`, la que usa la historia para arrancar los minijuegos de `MINIGAME.BIN`, tipos 1 a 74).

**Cuelgue por mensajes internos.** Cualquier `printf` del juego esperaba para siempre la respuesta de DECI2; el mapa `6:7` se congelaba. `sceDeci2ReqSend` ahora completa el envío y lo escribe como `[guest-print]`.

**Aritmética del R5900.** `SQRT.S` leía `fs` en vez de `ft` (95 instrucciones en 52 archivos generados y el traductor); `CVT.W.S` redondeaba en vez de truncar; `PINTH` usaba la mitad equivocada. `tools/test_fpu_operands.py` y `--test-events` lo comprueban. Con ello Battle muestra el estadio y los cuatro jugadores, y la CPU se mueve.

**Traductor nuevo de la VU1.** `tools/gen_vu1_fast.py` traduce cada microprograma completo a una función C++ (`aot/vu1_fast_<hash>.inc`, no versionado, se genera desde el volcado de `native/analysis/vu1_code`). Los tiempos y las colas se resuelven al traducir. Hay una traducción para la historia y diez para Battle. `BL3_VU_FAST=0` vuelve al motor anterior. Verificado bit a bit con `BL3_VU_REC`/`BL3_VU_BENCH` en el vestíbulo y en Battle (paquetes, datos, VF y VI iguales).

**Hilo gráfico.** Activo por defecto con envíos agrupados (`BL3_GS_THREAD=0` lo apaga). La captura de pantalla se hace en la frontera de cuadro (`ps2_present_sync.h`): 0 cuadros corruptos en 47 cargas, antes 2 de 37.

**Llamadas indirectas.** `dispatchGuestBranch` resolvía cada función dos veces; ahora una.

**Minijuegos de la historia.** Los guiones (`work/dig/CDDATA/00002.bin` y afines, instrucción `0x44`, manejador `0x26E6B0`) lanzan 57 tipos con número fijo, de `MINIGAME.BIN`. Los 70, 73 y 74 llevan `b=3` y el 72 `b=-1`.

- Los 74 tipos se lanzaron sin cierres ni destinos ausentes. El 71 comparte destino con el 0 en la tabla `0x49CE90`: es una entrada sin juego propio.
- El negro al terminar un minijuego era de la prueba: el guion hace después el fundido de entrada (instrucción `0x12`, `0x12C100`) y la petición de diagnóstico no lo incluye. El estado de la historia vuelve a `0x182800`; comprobado leyendo la memoria del juego.
- No se ha jugado ningún minijuego hasta ganarlo dentro de la historia.
- **Recorrido del guion 66 (23-12-2026):** sus 51 minijuegos se lanzaron desde el guion en una partida aislada. Ninguno cerró el juego ni pidió destinos ausentes. 38 terminaron y devolvieron el control a la historia (con el resultado "ganado" escrito en RAM por la prueba). Los otros 13 no acaban con pulsaciones al azar, pero se comprobó en imagen que se juegan con normalidad (puzle, rollo de papel, carreras, aparcamiento, golf, troncos, fábrica, teléfono…). No hay bloqueos conocidos.

**Puertas a pie.** Desde `0:1`, `0:2`, `0:4` y `1:2`, caminando hacia la salida, el juego cambia solo al exterior (`0:0`, `1:0`) y queda estable en `0x182800`. No se ha cruzado a pie de una zona a otra.

**Velocidad con SSAA 4x** (sin captura de pantalla, que frenaba las mediciones anteriores; personaje quieto, 6 s, EXE sin PGO `6fedef36…`): `0:0` 47,7; `1:0` 50,9; `2:0` 59,3; `2:22` 51,4; `3:0` 57,8; `4:0` 58,8; `4:10` 60,0. Los interiores medidos van a 60.

**EXE instalado:** `CECFB1325ACFC339…` (PGO). `--test-events`, `--test-interrupts` y `-ValidateOnly` correctos. Comparación con el anterior hecha con otra carga en el PC (Roblox y un `python` ajeno), dos pasadas de `0:0`/`1:0`: PGO 28,8/37,9 y 37,3/48,8; sin PGO 25,3/34,7 y 37,6/32,4. No concluyente: repetir con el PC libre. `BombermanLand3.nopgo.exe` es la versión sin PGO.

### Coste por cuadro en exteriores

Medido en ciclos de CPU por VSync del juego e hilo (`QueryThreadCycleTime`), poco sensible a otros programas. Media de dos pasadas, SSAA 4x, sin PGO. Copias previas en `backups/before_ee_cost/`.

| Hilo principal (Mciclos/VSync) | `0:0` | `1:0` |
|---|---|---|
| Antes | 40,6 | 44,6 |
| Primera tanda | 38,1 | 40,9 |
| Segunda tanda | 35,7 | 37,2 |

- Primera tanda: `gameCodeSlot` descarta el código principal con una comparación (antes, hasta 21 módulos por llamada); el IOP recibe sus ciclos en lotes de 4096 ciclos EE (antes 1024); `processPendingEvents` no crea una cola vacía; `GIF_STAT` sin búsqueda en tabla.
- Segunda tanda: los temporizadores del EE avanzan en pasos de 256 ciclos o más (menos de 1 us); `GifArbiter` reutiliza sus búferes y no ordena colas de un paquete.
- La VU1 sigue en unos 35 y 27 Mciclos/VSync.

**Cruce a pie entre zonas.** De Red (`0:0`, entrada 5) a Yellow (`2:0`) y del hotel (`6:0`, entrada 4) a Red (`0:0`), caminando, con llegada estable.

**EXE instalado:** `11BDF5012EB57AD3…` (PGO con los recortes anteriores; sustituye a `CECFB132…`). `--test-events`, `--test-interrupts` y `-ValidateOnly` correctos. Hilo principal + VU1, Mciclos/VSync, dos pasadas con carga externa variable:

| | `0:0` | `1:0` |
|---|---|---|
| Sin PGO | 73,5 / 97,9 | 76,7 / 79,3 |
| Con PGO | 84,1 / 62,4 | 79,5 / 73,6 |

Los ciclos también suben cuando otro programa comparte núcleo. En la pasada más limpia (hilo gráfico en unos 14 Mciclos), `0:0` pasa de 73,5 a 62,4 y llega a 57,0 fps. Falta confirmarlo jugando.

### Escenas de la historia y protección de partidas

- Los guiones están en 15 paquetes de `work/dig/CDDATA` (tabla: cantidad, y por guion desplazamiento y tipo; intérprete `0x2779E0`, 392 instrucciones en `0x2C69B0`, 374 con manejador). `0x278820` arranca los de un tipo.
- El barrido de escenas lanza cada guion del paquete de una zona escribiendo el contador de programa de una máquina de guion. No fuerza las condiciones de avance: un guion puede salir pronto si su condición no se cumple.
- `tools/launch_game.ps1` copia la carpeta de guardado en `partidas_copia/<fecha>` al iniciar, durante la partida (cada 5 s, solo si cambió) y al salir; conserva 40. Restaurar: con el juego cerrado, copiar sus carpetas `BISLPM-*` sobre `native/build/tools/ps2xRuntime/saves`.
- El lanzador ya no baja la prioridad del juego (`BelowNormal`): cedía CPU a cualquier otro programa.

### Cierre tras muchos cambios de mapa (memoria IOP)

- Síntoma: `IOP RPC worker did not signal completion within one IOP second` y cierre tras 38–86 cambios de mapa, en cualquier zona.
- Causa: el código de sonido libera sus bancos con `sceSifFreeIopHeap` (`0x1100F8`, llamada desde `0x13DEC4`, `0x13DFA4` y `0x13DFC4`), pero esa función del SDK y `sceSifFreeSysMemory` (`0x110080`) no estaban conectadas al runtime; solo lo estaba la reserva. Los bancos se acumulaban hasta agotar los 832 KiB (volcado: 320 bytes libres) y `MUS.IRX` reintentaba sin fin cargar un banco inválido (`0x28d8`, bucle en `0x6cc`).
- Cambios: funciones conectadas en `native/game_main.cpp` y `native/battle_sdk_bindings.inc` (Battle tenía el mismo hueco: `0x2A6E98`, `0x2A6E20`). Además, `IopMemory::allocate` avanzaba un cursor sin reutilizar huecos; ahora usa la primera posición libre. Por separado, el segundo cambio no evitaba el cierre.
- Pruebas: `testHeapReuse` en `ps2xIOP/tests/iop_import_tests.cpp`, `IopHeapBindings` en `tools/test_main_callbacks.py` y el recorrido de saltos de mapa.
- Diagnóstico: al agotarse una espera se imprimen hilos y semáforos con `[iop-state]`; `BL3_IOP_RAM_DUMP=<archivo>` guarda la RAM del IOP.

### Entrada corta de la VU1

- `VU1Interpreter::run` entra directo a la traducción rápida cuando no hay nada pendiente ni diagnósticos (`BL3_VU_QUICK=0` lo desactiva). Banco del vestíbulo: huella idéntica y mejor tiempo 704/688 ms antes, 626/633 ms después.
- PATH1 se entrega al GS sin copiarlo en el árbitro cuando su cola está vacía (`GifArbiter::processNow`).

**EXE instalado:** `461B9CB78E318E13…` (PGO, 2026-12-22). `--test-interrupts`, `--test-events` y `-ValidateOnly` correctos; 130 cambios de mapa seguidos sin cierre (antes caía en el 38); guiones 155–175 de la zona blanca sin cierre. Banco VU1: 417 ms frente a 449 ms del PGO anterior, misma huella.

**Barrido de guiones:** 1.082 en seis zonas (amarilla 171, verde 175, blanca 176, roja 188, azul 190, hotel 182), 3,5 s cada uno; más de la mitad seguía en marcha al acabar su tiempo. Único cierre: el de memoria IOP ya corregido. Entrando a mitad de guion, el 79 de amarilla saltó a una dirección inválida (`0x1CFAD0`): abre un menú cuyo número llega como parámetro del activador, que la prueba no da.

**Velocidad (SSAA 4x, con otra carga en el PC):** `0:0` 48,1; `1:0` 43,4; `2:0` 55,2; `2:22` 45,6; `3:0` 48,7; `4:0` 57,6.

**Historia avanzada (partida aislada, indicadores puestos en RAM):** 26 mapas con las zonas completas y los mismos 26 con el final activado, sin cierres. Escena de llegada a la zona (indicador 21; antes llamada por error "jefe de zona superado") en `1:0`, `2:0`, `3:0` y `4:0`: las cuatro corren entre 13 y 20 s, terminan y vuelven al reposo de la historia (`0x182800`). En la zona roja ese indicador deja la historia esperando; según los guiones no se activa allí. No se ha comprobado llegar a esas escenas jugando.

**Escenas por dentro (`bloques.py`):** Blue 90, Green 88, White 101, Yellow 90 y Red 89 tramos. Único cierre, el mismo en las cuatro primeras: JALR `0x1CFAD0` al abrir el menú del guion 79. Es el menú de tienda: `0x16D9C0` busca los artículos en una tabla por zona y mapa (35 tiendas, p. ej. `3:12`, `4:21`), y la prueba lo abría en los exteriores, que no están en la tabla; la lista queda vacía y el código original del juego lee fuera de ella. Abierto en las tiendas `0:9`, `1:21`, `2:21`, `3:12` y `4:21`, el guion completo termina sin cierre. No es un fallo del port ni se ha cambiado código por ello.

**Minijuegos dentro de la historia:** lanzados por su propio guion en `1:0` y jugados hasta el final, con el resultado puesto a 1 (ganado) en la RAM de una partida aislada. Guion 74, juego 8: termina a los 214 s, entrega el premio 8 (banco `0x37AA99`) y vuelve al reposo. Guion 66, juego 0x16: termina a los 180 s, entrega el premio 22, muestra el aviso y vuelve al reposo. `0x25BE20` decide la victoria comparando la puntuación con el objetivo del minijuego. Sin comprobar: ganar con el mando.

### Interrupción de fin de DMA VIF1 (23-12-2026)

- **Cómo funciona el original:** el hilo de dibujo (`0x12EBF0`, prioridad 20) lanza el canal 1 y duerme en un semáforo (`0x12ED9C`). Lo libera el manejador DMAC `0x12EBB0` al terminar la transferencia. Mientras duerme corre la lógica (prioridad 50). Después sondea `CSR.FINISH`.
- **Fallo del port:** con `BL3_VU_WORKER=1` la interrupción se entregaba al lanzar. El hilo de dibujo despertaba enseguida y bloqueaba el EE en `CSR` durante todo el cuadro de la VU1; lógica y VU1 iban en serie.
- **Cambio:** el trabajo en cola emite `EeEventType::Dmac` al terminar (`g_onVif1DmaConsumed`, `ps2_memory.cpp`) y el planificador llama entonces a los manejadores. `CHCR` y `D_STAT` siguen actualizándose al lanzar. `BL3_VIF1_IRQ_AT_KICK=1` restaura lo anterior.
- **Diagnóstico nuevo:** `[ee-drain]` con `BL3_PERF=1`: milisegundos por segundo que el EE espera en cada registro.
- **Cola del GS:** con el hilo de comandos GS, la interrupción se emite detrás de los paquetes encolados (`CommandKind::Vif1Done`, `g_gsRaiseVif1AfterQueue`). La espera en `CSR` bajó de 58 a 6-10 ms por segundo.
- **Reloj del EE:** cuando un evento despierta al EE inactivo, el tiempo dormido se suma ahora al reloj (`waitForEvent`); antes se perdía y retrasaba el VBlank.
- **Recortes sin cambio de comportamiento:** planificador sin mutex ni reloj cuando no hay nada pendiente, elección de hilo IOP en una pasada, temporizadores EE en línea (`ee_timer_fast.h`) y salida rápida de `schedulePendingDma`. Su ganancia por separado no se midió.
- **Cómo medir la velocidad:** `dvsync` de `[bl3:perf]` es el reloj del juego. `fps`, `presents` y `guest_ticks` cuentan imágenes mostradas; las tablas de velocidad anteriores de este documento usan esas cifras. En los exteriores la lógica avanza 30 pasos por segundo como máximo observado.
- **Medida al caminar** (SSAA 4x, sin PGO, dos pasadas, otras partidas y Roblox abiertos): `0:0` 25-30 pasos/s, `1:0` 29-30, `2:0` 29-30, `3:0` 28-30, `4:0` 30; `dvsync` mediana 60, mínimo 52. La PGO anterior (`461B9CB7…`) daba 18-29 en `1:0`, con `dvsync` 40-54 en `0:0`.

### Historia de partida nueva a los créditos (23-12-2026)

Detalle en `reports/agentes/historia_completa.md` (EXE `virq2`, anterior a los últimos cambios de cola GS y reloj).

- Un solo proceso fue de partida nueva a prólogo, hotel, Red, Blue, Yellow, Green, White, torre, primer final, final verdadero, créditos, título y continuar, sin cierres ni congelaciones. Se usó `warp` hasta las puertas y se cruzaron andando.
- Forzado: las 150 piezas (`0x37AA99`) para el final verdadero. No se ganó ningún minijuego.
- La línea de salida entre zonas (`s22`) no comprueba piezas, pero las barreras anteriores (`s59`) sí; el `warp` deja al jugador detrás de ellas. El indicador 21 lo pone `s22` al cruzar una puerta; `s97` a `s100` son escenas de llegada. Las piezas abren las atracciones y, tras el primer final, el ascensor final pide las 150.
- `0x182800` no basta para decir que la historia está en reposo: sigue así durante las escenas de tipo 2. Las comprobaciones anteriores basadas solo en ese valor pueden haber dado escenas por acabadas antes de tiempo.
- 130 cambios de mapa seguidos con el EXE nuevo (`virq5`): sin cierres.
- Regresión con `virq2`: 78 cargas de mapa en estados avanzados, 5 tiendas, 6 minijuegos (resultado forzado) y 60 bloques de guion en `2:0` y `4:0`, sin cierres.
- **`0x181E20` no es un bloqueo:** es la partida clásica de Bomberman (`BOMHOUSE.BIN`, nodo tipo 17, opcode `0xA5`). Se abre con el byte `+0x69` del nodo tipo 9 y el parámetro en `+0x6C`. Con `virq5` se abrió tres veces (parámetros 0, 1 y 2, marca puesta en RAM), se dejó con Start, abajo y Círculo, y volvió a `0x182800` las tres. No se ha ganado ninguna.

### Minijuegos ganados con el mando (23-12-2026)

Detalle en `reports/agentes/victorias_reales.md` (EXE `virq5`, sin escribir en RAM durante la partida).

- Atracciones 29, 36, 111, 113 y 55: ganadas con el mando, resultado 1, pieza del mismo número entregada y vuelta a la historia. La 10 se ganó con la pieza ya obtenida.
- Derrota en la 36: sin pieza, control devuelto y repetición correcta.
- El empate con el objetivo gana (`0x25BE20`; comparaciones enteras, iguales en el C++ generado).
- El segundo parámetro del guion 66 es el número de atracción, que coincide con el de la pieza, no el tipo de juego. La pieza la entrega el cierre del minijuego (`0x3F87D0`) según el nodo tipo 8 (`+0x9C`); por eso forzar el nodo 9 casi nunca daba pieza.
- Sin ganar con el mando: el resto de atracciones.

### Minijuegos fuera del guion 66 (23-12-2026)

Detalle en `reports/agentes/minijuegos_historia.md`. Son 47 casos en diez zonas: 5 retos, 4 karts, 2 mesas de cartas y 36 máquinas de monedas. Todos arrancan y devuelven el control, sin `missing-target`.

- Retos, karts y cartas: `virq5`, por el detector del propio mapa. Máquinas: guion inyectado, 99999 monedas en RAM y `virq2` (solo `6:7`/`0x44` se repitió con `virq5`).
- El resultado "ganado" se forzó en los retos y karts. Ninguno se ha ganado con el mando.
- `0x51` lanza Bomberman Kart y `0x52` lee su resultado (nodo 9, `+0x5C`, 2 = ganado). Los mapas abren atracciones con `0x06`.
- Castillo y torre no lanzan minijuegos. No se localizó ningún combate de jefe lanzado por estas instrucciones.

### EXE instalado (23-12-2026)

- PGO `E5301550C443DCBDC0AA69436B21ED8DD5C8A4EBD47FF7F2E4B0252156FDBAD4`, con las mismas fuentes que `virq5`. La versión sin PGO queda en `BombermanLand3.nopgo.exe`.
- `--test-interrupts`, `--test-events` y `launch_game.ps1 -ValidateOnly`: código 0. 130 cambios de mapa seguidos: sin cierres ni errores.
- Al caminar (SSAA 4x), PGO y sin PGO llegan al máximo observado de 30 pasos/s en `0:0`, `1:0`, `2:0`, `3:0` y `4:0`. Con PGO hubo una muestra de 8 pasos/s en `0:0`, en la primera dirección tras cargar; no se ha investigado. La ventaja de la PGO no se aprecia en esta medida, porque ambas tocan el tope.

### Torre, castillo, mazmorra y vehículos (23-12-2026)

Detalle en `reports/agentes/zonas_restantes.md`. Zonas 12, 7, 16, 17 y 21: se entra y se sale sin cierres.

- **Corrección sobre el primer final:** exige las 25 piezas blancas (100 a 124). La puerta de `13:2` anterior al ascensor final las comprueba (`00434` s115/s59). El recorrido de `historia_completa.md` se la saltó con `warp` a la entrada 8. Con las piezas puestas en RAM se llega andando y el final sale completo.
- La mazmorra (zona 7) se abre después del primer final (F56, que sale de F18).
- Guardar en `13:2` antes del final y cargar en otro proceso conserva indicadores y piezas; se aparece en `6:16`.
- **Cuelgue solo visto con `warp`:** visitar Green antes que Yellow deja sin terminar la llegada a Yellow (`00006` s98 espera al personaje 11, que s121 no crea con F15=1). El guion original tiene la misma condición. Según los datos, la puerta de Red a Green pide piezas que dependen de una ganada en Yellow; no comparado con consola ni emulador.
- Sin comprobar: ganar jugando las 25 piezas blancas, los minijuegos de 16, 17 y 21, la puerta a `7:1` y varias puertas interiores (lista en el informe).
- Puerta de Red a Green comprobada andando con la PGO y solo la pieza 12: no se abre. Pide 2, 3, 4, 7, 12, 17, 20, 21 y 22; la 3 depende de F123 (pieza 74 o estar ya en Green). No se encontró otra vía a Green en los guiones. No se comprobó un menú que parece de depuración (`s0`/`s1`) y también pone F123.
- El mensaje de `6:2` (`s53`) es el aviso de que no hay BOM pad activado; se cierra con Círculo dos veces.

### Carrera de kart completa (23-12-2026)

Con la PGO instalada, en `1:14`, por el camino auténtico y sin escribir en RAM: cuatro carreras de dos vueltas terminadas en 7.º u 8.º puesto. Funcionan el conteo de vueltas, la clasificación, la repetición, «Reintentar» y «Volver» (sin pieza, control devuelto). Sin errores; mediana de 58,9 fps. Sin comprobar: ganar con el mando y terminar carreras en `2:19`, `3:14` y `4:1`. Detalle en `reports/agentes/minijuegos_historia.md`.

### Piezas para el primer final (23-12-2026)

Detalle en `reports/agentes/victorias_reales.md` (PGO instalada).

- Ganadas con el mando, sin escribir en RAM: blancas 102, 106, 107, 111, 112 y 113 (6 de 25). Tras guardar y cargar en otro proceso siguen las 102, 106, 107 y 112.
- 100, 104, 120 y 124 se entregan al completar los conjuntos de Red, Blue, Yellow y Green. Por tanto, el primer final exige de hecho las 125 piezas 0 a 124.
- Las 25 tienen vía en los guiones (lectura estática). Las otras 19 no se han obtenido jugando, ni se ha abierto la puerta de `13:2` sin piezas puestas en RAM.

### Tirones de imagen y retraso del mando (23-12-2026)

- **Causa:** la ventana esperaba a que la GPU terminara todo lo pendiente antes de mostrar cada imagen. En escenas cargadas eso incluía la mayor parte del cuadro siguiente. La imagen salía a intervalos desiguales y, durante la espera, el juego seguía viendo el estado anterior del mando.
- **Cambio** (`ps2_runtime.cpp`): la espera ocurre en un hilo propio (`PresentLatchThread`). Si la imagen no está lista en 10 ms, sigue la anterior y la nueva se muestra en un turno posterior. El mando se lee cada 3 o 4 ms durante las esperas. El reloj del juego no cambia.
- **Prioridad:** el proceso pide prioridad algo superior a la normal en CPU y GPU. `BL3_HOST_PRIORITY=0` la desactiva y `BL3_PRESENT_THREAD=0` recupera la espera antigua.
- **Medición:** mismo ejecutable, misma ruta hasta el vestíbulo, 56 s, ventana oculta y otros programas abiertos. `[pad-gap]` aparece con `BL3_PERF=1`.

| | Sin el cambio | Con el cambio |
|---|---|---|
| Mayor tiempo sin leer el mando | 78 ms | 16 ms |
| Veces por encima de 20 ms | 1282 | 0 |
| Mayor intervalo entre imágenes | 78 ms | 33 ms |

- **Sin comprobar:** minijuegos de precisión jugados con la ventana visible.

### Preparación de la traducción al español (23-12-2026)

- `tools/translation_book.py` crea un libro con los textos distintos de las tablas principales. `tools/translation_batches.py` los reparte y los vuelve a unir. Hay 12043 mensajes insertados en 171 tablas; dos no se insertan por falta de textura. La guía está en `native/localization/TRADUCCION.md`, fuera de Git porque la carpeta contiene texto original.
- Los códigos `8100` y `8101` no llevan argumento: la palabra siguiente es texto. `main_messages.py` lo leía mal.
- Muchas tablas usan fuentes guardadas en otro bloque. `main_patch.py` y `main_patch_many.py` ya las admiten.
- `launch_game.ps1 -Idioma es` lee la carpeta `work/localized/es`, creada con `tools/build_localized_folder.py`. El port toma los archivos de la carpeta del ELF antes que los de la ISO, por eso una ISO modificada no cambia los textos. Sin esa opción se abre la versión japonesa.
- **Pantalla negra al arrancar en español.** El descompresor del juego (`0x12a010`) solo pone a cero los 256 cursores; el diccionario conserva posiciones del bloque anterior. `digtool.compress` usaba entradas sin escribir como si valieran 0 y el juego recibía datos corruptos. Ahora solo usa entradas escritas por el propio bloque, y `decompress` rechaza las demás. Comprobado en 93 bloques originales: ninguno usa entradas sin escribir.
- **Letras equivocadas en los menús.** Las tablas de menú no indican su fuente: el juego elige una de varias que comparten los glifos 0 a 268 (3/3, 3/9, 405/1 y 405/3 de `CDDATA`; 3/2 y 3/7 para los diálogos). El primer paquete añadía las letras latinas solo a una, con otro número en cada caso, y el resto mostraba kanji. Ahora todas empiezan en el mismo número (600 y 378). La tabla `0x2bfdc0` del ejecutable da la textura y la fuente de cada tipo de texto. La fuente 405/3 es de 8 bits con borde y paleta por página; `main_font.extend_colour_texture` la amplía con el mismo estilo.
- **Sí y No.** Son 12 textos fijos de `SLPM_626.43`, en 6 parejas. La función `0x14ddb0` busca cada dos bytes en la fuente 405/3. `build_localized_folder.py` los cambia solo en la copia de `work/localized/es`.
- Con estos cambios se insertan 12043 mensajes en 171 tablas (86 bloques). No se ha comprobado en partida.
- **Rótulos dibujados.** `tools/sprite_labels.py` redibuja en español las palabras de los menús que son imágenes (18 mapas de piezas en 16 bloques). Lee la textura de 8 bits o RGBA, reutiliza el espacio de las letras japonesas y ajusta las piezas. Comprobado solo sobre los archivos, no en el juego.
- **Modo de cápsulas y palabras dentro de texturas.** `tools/small_text.py` traduce 586 textos del ejecutable en su mismo hueco y añade las letras españolas a su fuente de 6x12. `sprite_labels.redraw` cambia las palabras fijas de las texturas que lista `es/texturas.json`. Comprobado solo sobre los archivos, no en el juego.

### Filtro de imagen (24-12-2026)

- **Qué hace:** da más nitidez, limitada por los píxeles vecinos para no crear halos, y colores algo más vivos. Está en `runtime/bl3_present_filter.h` y actúa solo al dibujar la imagen terminada en la ventana. No cambia la velocidad ni la lógica del juego.
- **Uso:** activado por defecto. F9 lo quita o lo pone durante la partida. `launch_game.ps1 -SinFiltro` arranca sin él.
- **Coste:** `BombermanLand3.exe --test-filter` mide en ventana oculta, a 1920x1080, 48-60 µs de GPU por imagen con filtro y 33 µs sin él. Comprueba también que un gris liso no cambia.
- **EXE:** `377D4C0D94A8…` (PGO con el perfil anterior: 18082 de 18084 funciones lo usan).
- **Sin comprobar:** el aspecto dentro del juego y los FPS durante una partida.

### Pantalla negra en el minigolf (23-12-2026)

- **Síntoma:** destellos negros alrededor de la bola, sobre todo al bajar una pendiente.
- **Causa:** el juego escala la sombra de la bola con `1 - 1/altura` (`MINIGAME`, `0x4680A0`). La cuenta usa los números de doble precisión por software del compilador original. En `0x11A4F4` (`_fpadd_parts`) un `BLTZL` mira el signo de una resta de 64 bits, y el recompilador generaba `GPR_S32`, que solo mira los 32 bits bajos. Con alturas pequeñas salía +47 en vez de -47 y la sombra cubría la pantalla.
- **Corrección:** `control_flow_emitter.cpp` usa `GPR_S64` en `BLEZ`, `BGTZ`, `BLTZ` y `BGEZ` y sus variantes. Los resultados de 32 bits ya se guardan con el signo extendido, así que no cambian. En el código ya generado (`native/generated`, no versionado) se aplicó la misma sustitución en 6977 comparaciones de 3608 archivos. Al volver a generar sale igual con el generador corregido.
- **Prueba:** `--test-interrupts` ejecuta `1 - 1/h` con las rutinas del juego y compara con el resultado del PC.
- **Descartado:** el motor rápido de la VU1. Una grabación con el fallo da los mismos resultados con el motor rápido y con el intérprete.
- **Diagnóstico nuevo, apagado por defecto:** `BL3_BLACK_PROBE=<carpeta>` guarda los cuadros casi negros y `BL3_VU_BENCH_TRACE=<archivo>` escribe una huella por trabajo de la VU1.
- **Comprobado:** minigolf en segundo plano con la misma secuencia de golpes que lo provocaba: ningún destello parcial en 5160 cuadros. Queda un cuadro negro con el marcador visible en cada cambio de cámara tras un golpe; parece el fundido del juego, sin confirmar con la consola original.
- **Tirones:** 80 s de minigolf en español, sin capturas y en ventana oculta: 60 FPS y ningún intervalo de lectura del mando por encima de 20 ms (peor, 10 ms). Zonas grandes sin medir con este EXE.
- **EXE:** `9D5C40D223A3…` (PGO con el perfil anterior).
- **Sauna:** funciona bien, confirmado por el usuario.
