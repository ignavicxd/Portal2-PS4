# Portal 2 para PS4

[English](README.md)

Port nativo de Portal 2 para PS4 con GoldHEN. La versión Linux del juego se recompila para la CPU de la PS4
y se dibuja con DXVK y Mesa RADV.

No incluye archivos del juego. Necesitás tener Portal 2 en Steam: el instalador lo descarga y arma en tu PC
los archivos para la PS4.

## Estado

Versión temprana, probada en una sola consola: una PS4 modelo base (no Pro) con firmware 12.50 y GoldHEN.
No se probó en Pro, Slim ni otros firmwares.

Funcionan el modo de un jugador y el cooperativo en pantalla dividida. Usa la build 25240193 de Portal 2 en
Steam.

| | FPS |
|---|---|
| Menús | 60 |
| Capítulo 2, zonas livianas | 57-59 |
| Escenas pesadas | 38-46 |
| Cooperativo en pantalla dividida | 15-25 |

1080p con VSync, medido con el contador del juego.

## Funciones

- DualShock 4 con botones de PlayStation en pantalla, vibración y sonido por el parlante del mando (PotatOS,
  pistola de portales).
- Cooperativo en pantalla dividida directo desde el menú principal.
- Audio 5.1.
- Voces y textos en inglés, español, francés, alemán y ruso, subtítulos en otros 22 idiomas. El juego usa el
  idioma de la PS4, salvo que elijas otro en el instalador.
- Sin las opciones de menú que necesitan internet.
- Build multihilo optimizada con PGO. Memoria ajustada para que el cooperativo no se quede sin RAM.
- Contador de FPS, se apaga con `+cl_showfps 0` en `launch.args`.

## Requisitos

- PS4 con GoldHEN y el servidor FTP activado
- PC con Windows 10/11 (o Linux) en la misma red, 16 GB de RAM, unos 15 GB libres más 8 GB en C: para WSL
- Portal 2 en Steam

## Instalación

![Instalador](docs/installer.png)

1. Bajá `Portal2-PS4.pkg` y `Portal2-PS4-Installer-Windows.exe` de Releases en la misma carpeta.
2. Abrí el instalador (tiene botón para pasarlo a español). Encuentra la PS4, descarga el juego con SteamCMD
   (la contraseña de Steam se escribe en la ventana de SteamCMD), instala WSL si hace falta y arma los
   archivos del juego. La primera vez tarda entre 30 minutos y 2 horas.
3. En la PS4, instalá el paquete desde Ajustes de depuración > Juego > Package Installer y abrí Portal 2 PS4.

Para sumar idiomas o actualizar, volvé a abrir el instalador.

## Archivos en la consola

```
/data/portal2/game          Portal 2
/data/portal2/app           archivos que arma el instalador
/data/portal2/user          partidas y configuración
/data/portal2/logs          registros
/data/portal2/launch.args   opciones extra de arranque, una por línea
```

Si reportás un error, adjuntá `logs/session-1.log`.

## Problemas conocidos

- Nada online: amigos, cooperativo online, workshop, logros, partidas en la nube.
- El modo desafío del cooperativo no está en el menú.
- El cooperativo va a 15-25 fps.
- No hay instalador para Mac.

## Compilar

Los comandos están en el [README en inglés](README.md#building).

## Créditos

Basado en [source-recomp](https://github.com/kanapitsas/source-recomp). GPL-3.0, licencias de terceros en
`THIRD_PARTY.md`. Portal 2 es © Valve. Sin relación con Valve ni Sony.
