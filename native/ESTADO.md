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
