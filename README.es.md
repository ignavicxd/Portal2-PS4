# Portal 2 para PS4

[English](README.md) · **Español**

Portal 2 corriendo de forma nativa en una PS4 con jailbreak (GoldHEN). No es un emulador ni un streaming: la
versión Linux del juego de Valve se recompila de antemano para la CPU de la consola, se dibuja en la GPU de
la PS4 con DXVK y Mesa RADV, y se juega con el DualShock 4.

> **No incluye archivos del juego.** Necesitás tu propia copia de Portal 2 en Steam. El paquete solo trae el
> código de este proyecto; todo lo que sale del juego lo arma el instalador en tu propia PC.

## Estado

> 🧪 **Versión temprana.** Se juega, pero se probó en una sola consola. Puede haber errores.

| | |
|---|---|
| **Probado en** | PS4 modelo base (CPU 1,6 GHz, no Pro), firmware **12.50**, **GoldHEN** |
| **Sin probar** | PS4 Pro, PS4 Slim, otros firmwares (puede que anden) |
| **Versión del juego** | Portal 2 build 25240193 de Steam (el instalador baja exactamente esa) |
| **Un jugador** | Jugable: menú principal, capítulos, partidas guardadas, cargas |
| **Cooperativo** | Pantalla dividida con dos DualShock 4 (cooperativo online: no) |
| **Imagen** | 1920×1080, VSync activado |

Rendimiento medido (contador de FPS del juego):

| Dónde | FPS |
|---|---|
| Menús | 60 |
| Campaña, escenas livianas (capítulo 2) | 57–59 |
| Campaña, escenas pesadas | 38–46 |
| Cooperativo en pantalla dividida | 15–25 |

## Funciones

- **El juego real**: el código de Valve, con sus menús, mapas, partidas y selección de capítulos.
- **DualShock 4**: botones de PlayStation en pantalla y en las opciones del mando, vibración, y las frases
  de GLaDOS como PotatOS, la pistola de portales y los avisos por el **parlante del mando**.
- **Cooperativo en pantalla dividida**: Cooperativo en el menú principal entra directo a pantalla dividida
  con dos DualShock 4.
- **Idiomas**: voces y textos en inglés, español, francés, alemán y ruso; textos y subtítulos en italiano,
  portugués, polaco, japonés, chino, coreano y más (con voces en inglés). El juego sigue el idioma de la PS4
  o uno que elijas.
- **Sonido envolvente 5.1** y voces MP3 de Miles.
- **Menús sin opciones online**: se ocultan las que necesitan internet (tienda de Steam, workshop,
  cooperativo online).
- **Aprovecha toda la consola**: los hilos del juego se reparten entre los núcleos de la CPU, y el build
  está optimizado con perfiles (PGO).

## Qué necesitás

- Una PS4 con **GoldHEN** y su **servidor FTP** prendido (menú de GoldHEN → Server Settings → FTP).
- Una PC con **Windows 10/11** (o Linux) en la misma red, con 16 GB de RAM o más, ~15 GB libres para bajar
  el juego y ~8 GB libres en C: (donde WSL guarda sus archivos).
- Una cuenta de Steam que tenga **Portal 2**.

## Instalación

1. En **Releases** bajá `Portal2-PS4.pkg` y `Portal2-PS4-Installer-Windows.exe` y ponelos en la misma
   carpeta.
2. Abrí el instalador. Tocá **Buscar** para encontrar la PS4, escribí tu usuario de Steam, marcá tus
   idiomas y tocá **INSTALAR**. El instalador:
   - baja Portal 2 con **SteamCMD**, la herramienta oficial de Valve (SteamCMD abre su propia ventana para
     tu contraseña y el código de Steam Guard; el instalador nunca los ve);
   - instala **WSL** (Ubuntu 24.04) si hace falta y arma los archivos del juego con tu copia
     (30 min a 2 h la primera vez);
   - sube todo a la PS4 (si se corta, sigue donde quedó) y el paquete a `/data/pkg`.
3. En la PS4: Ajustes → Ajustes de depuración → Juego → Package Installer → instalá **Portal 2 PS4**.
4. Abrí **Portal 2 PS4**.

Para sumar un idioma o pasar a un release nuevo, abrí el instalador otra vez: solo rehace lo que cambió.

## En la consola

```
/data/portal2/game          tus archivos de Portal 2
/data/portal2/app           archivos del juego armados en tu PC (game.so, prep, mods, padspeaker)
/data/portal2/user          partidas y configuración
/data/portal2/logs          registros de cada sesión (adjuntá session-1.log al reportar un error)
/data/portal2/launch.args   argumentos extra, uno por línea (env:NOMBRE=valor define una variable)
```

## Limitaciones conocidas

- Nada online: sin amigos de Steam, cooperativo online, workshop, logros ni partidas en la nube.
- El modo desafío del cooperativo no se puede abrir desde el menú.
- El cooperativo en pantalla dividida va a 15–25 fps.
- Todavía no hay instalador para Mac (los archivos del juego necesitan Windows con WSL, o Linux).

## Compilar desde el código

Todo se compila en WSL Ubuntu 24.04; los comandos están en el [README en inglés](README.md#building-from-source).

## Créditos y licencia

Basado en [source-recomp](https://github.com/kanapitsas/source-recomp) (Portal 2 recompilado para macOS e
iOS). GPL-3.0 (ver `LICENSE`); código y licencias de terceros en `THIRD_PARTY.md`. Portal 2 es © Valve
Corporation; este proyecto no está afiliado ni respaldado por Valve ni Sony.
