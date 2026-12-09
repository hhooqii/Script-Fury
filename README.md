# Script-Fury

Juego de héroes contra monstruos sobre una grilla, hecho en C con hilos (`pthread`) y SDL2.
Cada héroe y cada monstruo es un hilo; cada casilla del mapa tiene su propio mutex, así que dos
entidades nunca ocupan la misma casilla.

![héroe](heroe.png)

## Cómo se juega

Controlas al **héroe 1** (el del marco celeste). Las casillas amarillas translúcidas muestran
hasta dónde llega su ataque.

| Tecla | Acción |
|---|---|
| `W` `A` `S` `D` o flechas | Moverse una casilla (mantener apretado para seguir caminando) |
| `Espacio` | Atacar al monstruo más cercano dentro del rango (mantener apretado para repetir) |
| `R` | Jugar de nuevo (al terminar la partida) |
| `Esc` | Salir |

- **Monstruos** (cuadrados rojos): empiezan pasivos. Si un héroe entra en su rango de visión se
  ponen en alerta (más claros), avisan a los monstruos cercanos y persiguen al héroe más cercano.
- **Otros héroes** (`HERO_2`, `HERO_3`, ...): son aliados que siguen solos el camino `HERO_n_PATH`
  del archivo de configuración.
- Una línea corta de color muestra quién acaba de atacar a quién: amarilla para los héroes,
  naranja para los monstruos.
- **Ganas** cuando mueren todos los monstruos. **Pierdes** si muere tu héroe.
  Al terminar aparece un cartel con el resultado, los monstruos derrotados y el tiempo.

Tu héroe da pasos bastante más rápido que los monstruos (0,18 s contra 0,8 s), así que conviene
atacar desde lejos y retroceder en vez de quedarse parado recibiendo golpes. Los tiempos están
arriba de `game2.cpp` (`PLAYER_MOVE_COOLDOWN`, `PLAYER_ATTACK_COOLDOWN`, `MOVEMENT_DELAY`, ...).

### Modo demo

`./game2 config.txt --demo` no te deja controlar a nadie: todos los héroes siguen su camino solos,
como en la primera versión. La partida termina con victoria, derrota o "héroes a salvo" (todos
llegaron a su destino y ningún monstruo los persigue).

## Requisitos

- Linux con `g++`, `make`, SDL2 y SDL2_image (con sus headers de desarrollo).

Debian / Ubuntu:

```sh
sudo apt update
sudo apt install build-essential libsdl2-dev libsdl2-image-dev
```

## Compilar y correr

```sh
make              # compila ./game2
make run          # juega con config.txt (1 héroe, 3 monstruos)
make run-grande   # juega con ejemplo3.txt (2 héroes, 12 monstruos)
make run-demo     # config.txt en modo demo

./game2 <archivo_config> [--demo] [--auto]
```

- `--demo`: los héroes siguen su camino solos (sin jugador).
- `--auto`: cierra la ventana sola 2 segundos después de terminar la partida (útil para pruebas).
  Con `SDL_VIDEODRIVER=dummy` se puede correr sin pantalla.

## Formato del archivo de configuración

```
GRID_SIZE 15 10                  # ancho alto

HERO_1_HP 100
HERO_1_ATTACK_DAMAGE 30
HERO_1_ATTACK_RANGE 2            # distancia Manhattan
HERO_1_START 2 2                 # x y
HERO_1_PATH (3,2) (4,2) (5,2)    # solo se usa en héroes aliados y en modo demo

MONSTER_COUNT 3

MONSTER_1_HP 50
MONSTER_1_ATTACK_DAMAGE 15
MONSTER_1_VISION_RANGE 4
MONSTER_1_ATTACK_RANGE 1
MONSTER_1_COORDS 6 4
```

- Se pueden definir tantos héroes (`HERO_2_...`, `HERO_3_...`) y monstruos como se quiera.
- El héroe 1 es el del jugador, así que su `HERO_1_PATH` se ignora (salvo en modo demo).
- Las líneas que empiezan con `#` se ignoran.
- El programa rechaza configuraciones donde una entidad parta fuera del grid o en la misma
  casilla que otra.
- Si el grid no cabe en la ventana de 1200x800, las casillas se achican automáticamente.

## Archivos

| Archivo | Qué es |
|---|---|
| `game2.cpp` | Versión principal (SDL2). |
| `legacy/game1.cpp` | Primera versión, solo en terminal. |
| `config.txt`, `ejemplo3.txt` | Escenarios de ejemplo. |
| `heroe.png` | Sprite del héroe (48x48). |

## Pendiente

- Sprites para los monstruos, sonido y animaciones.
- Varios niveles, obstáculos y búsqueda de caminos para los monstruos (hoy se mueven primero en X
  y luego en Y).
- Distintos tipos de monstruos, objetos y mejoras.
