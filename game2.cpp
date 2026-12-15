#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>
#include <math.h>
#include <stdarg.h>
#include <time.h>
#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>

// Estados de los héroes
#define MOVING 0
#define FIGHTING 1
#define DEAD 2
#define ARRIVED 3      // terminó su camino (solo en modo demo; sigue en el mapa y puede ser atacado)

// Estados de los monstruos
#define PASIVO 0
#define ALERTA 1
#define MUERTO 2

// Tipos de monstruo (cambian solo la apariencia)
#define TIPO_SLIME 0
#define TIPO_ESQUELETO 1
#define SPRITE_SIZE 16 

// Resultado de la partida
#define EN_CURSO 0
#define VICTORIA 1
#define DERROTA 2
#define HEROES_LLEGARON 3

#define MOVEMENT_DELAY 800000      // 0.8 segundos
#define ATTACK_DELAY 600000        // 0.6 segundos
#define LOCK_RETRY_DELAY 50000     // 0.05 segundos
#define SLEEP_SLICE 50000          // los sleeps se parten en tramos de 0.05 s para poder cortarlos

// Héroe controlado por el jugador
#define TICK_JUGADOR 20000             // el hilo del jugador revisa el teclado cada 0.02 s
#define PLAYER_MOVE_COOLDOWN 180000    // 0.18 segundos entre pasos
#define PLAYER_ATTACK_COOLDOWN 450000  // 0.45 segundos entre ataques
#define INPUT_BUFFER 250000            // una tecla apretada "se recuerda" 0.25 s hasta que se pueda usar

// Configuración visual
#define WINDOW_WIDTH 1200
#define WINDOW_HEIGHT 800
#define CELL_SIZE 50               // tamaño máximo de casilla; se achica si el grid no cabe
#define MIN_CELL_SIZE 6
#define OFFSET_X 50
#define OFFSET_Y 50
#define FX_FRAMES 7                // cuántos frames dura la línea de un ataque (~0.2 s)

#define ALEATORIO_PROB_ESQUELETO 40    // % de esqueletos; el resto son slimes
#define ALEATORIO_DISTANCIA_EXTRA 2    // nacen a (visión + esto) casillas de los héroes, para no empezar en alerta
#define ALEATORIO_TOPE_DENSIDAD 4      // máximo número de monstruos por casilla

// Pantallas
#define PANTALLA_MENU 0
#define PANTALLA_JUEGO 1
#define PANTALLA_MODOS 2

// Modos de juego (se eligen después de JUGAR)
#define MODO_CONFIG -1     // sin modo: los monstruos salen del archivo de configuración (--auto y --demo)
#define MODO_FACIL 0
#define MODO_MEDIO 1
#define MODO_DIFICIL 2
#define MODO_INFINITO 3
#define NUM_MODOS 4

// Modo infinito: oleadas de monstruos que no terminan nunca
#define POOL_INFINITO 32       // espacios de monstruos que se reutilizan oleada tras oleada
#define OLEADA_BASE 3          // monstruos de la primera oleada
#define OLEADA_CRECE 2         // cuántos más trae cada oleada nueva
#define OLEADA_MAX 16          // tope de monstruos por oleada
#define OLEADA_CURA 25         // vida que recupera el héroe al empezar cada oleada nueva
#define OLEADA_DISTANCIA 8     // los monstruos aparecen al menos a tantas casillas del héroe

// Puntaje
#define PUNTOS_SLIME 100
#define PUNTOS_ESQUELETO 150
#define BONUS_POR_VIDA 5       // al ganar: puntos por cada punto de vida que le quede al héroe
#define ARCHIVO_RECORDS "records.txt"

// Inventario: 4 ranuras que se usan con las teclas Q, W, E y R
#define INV_RANURAS 4
#define ITEM_NINGUNO 0
#define ITEM_POCION_VIDA 1
#define ITEM_POCION_FUERZA 2
#define NUM_ITEMS 3                // incluye ITEM_NINGUNO
#define POCION_VIDA_CURA 40        // vida que devuelve la poción de vida
#define FUERZA_DURACION_MS 10000   // cuánto dura la poción de fuerza
#define FUERZA_MULT 2              // la poción de fuerza multiplica el daño del jugador por esto
#define PROB_POCION_VIDA 65        // % de que el premio de una oleada sea poción de vida (el resto, fuerza)
#define AVISO_MS 3500              // cuánto dura en pantalla un mensaje de inventario

typedef struct {
    const char *nombre;
    const char *detalle;
    int monstruos;       // 0 = infinitos (oleadas)
    int pct_vida;        // vida de los monstruos respecto a la normal
    int pct_dano;        // daño de los monstruos respecto al normal
    int mult_puntos;     // multiplicador de los puntos por monstruo
} ConfigModo;

static const ConfigModo MODOS[NUM_MODOS] = {
    {"FACIL",    "TUTORIAL - 3 MONSTRUOS", 3,  70,  60, 1},
    {"MEDIO",    "8 MONSTRUOS",            8,  100, 100, 2},
    {"DIFICIL",  "16 MONSTRUOS",           16, 120, 110, 3},
    {"INFINITO", "OLEADAS SIN FIN",        0,  100, 100, 2},
};

typedef struct {
    const char *nombre;
    Uint8 r, g, b;       // color del marco de la ranura
} ConfigItem;

static const ConfigItem ITEMS[NUM_ITEMS] = {
    {"",                 0,   0,   0},
    {"POCION DE VIDA",   225, 60,  75},
    {"POCION DE FUERZA", 240, 170, 40},
};

static const char TECLAS_INVENTARIO[INV_RANURAS] = {'Q', 'W', 'E', 'R'};

typedef struct {
    int x;
    int y;
} Coordenada;

typedef struct {
    int id;
    int hp;
    int max_hp;
    int attack_damage;
    int attack_range;
    int current_x, current_y;
    Coordenada start_coords;
    Coordenada *path;
    int path_length;
    int path_capacity;
    int current_path_index;
    int estado;
    // Control del jugador (solo el héroe 1 fuera del modo demo)
    int input_dx, input_dy;        // dirección pedida: -1, 0 o 1
    int input_atacar;              // 1 mientras se mantiene apretado el botón de ataque
    int input_tap_atacar;          // 1 si se apretó el botón de ataque (aunque ya lo hayan soltado)
    int input_tap_dir;             // última dirección apretada (1..4), 0 si ya se atendió
    Uint32 fuerza_hasta;           // SDL_GetTicks() hasta el que dura la poción de fuerza (0 = sin efecto)
    // Efecto visual del último ataque
    int fx_frames, fx_x, fx_y;
    pthread_t thread;
    pthread_mutex_t mutex;
} Heroe;

typedef struct {
    int id;
    int hp;
    int max_hp;
    int attack_damage;
    int vision_range;
    int attack_range;
    int current_x, current_y;
    Coordenada start_coords;
    int estado;
    int is_alive;
    int tipo;
    int puntos;                    // puntos que da al morir
    int hilo_activo;               // 1 si tiene un hilo creado que aún no se une (lo toca solo el hilo principal)
    int terminado;                 // el hilo lo pone en 1 justo antes de terminar
    int fx_frames, fx_x, fx_y;     // efecto visual del último ataque
    pthread_t thread;
    pthread_mutex_t mutex;
} Monstruo;

typedef struct {
    int grid_width;
    int grid_height;
    int hero_count;
    int monster_count;
    Heroe *heroes;
    Monstruo *monstruos;
    pthread_mutex_t print_mutex;
    pthread_mutex_t *grid_mutexes;

    // Hilos realmente creados (para hacer join solo de esos)
    int heroes_creados;
    int monstruos_creados;
    int detener;                   // 1 = los hilos deben terminar lo antes posible
    int resultado;                 // EN_CURSO / VICTORIA / DERROTA / HEROES_LLEGARON
    int modo_demo;                 // 1 = todos los héroes siguen su camino solos (sin jugador)
    int pantalla;                  // PANTALLA_MENU, PANTALLA_MODOS o PANTALLA_JUEGO
    int modo;                      // MODO_*
    int seleccion_modo;            // opción resaltada en la pantalla de modos
    int puntaje;                   // puntos por monstruos derrotados (lo actualizan varios hilos)
    int bajas;                     // monstruos derrotados por el jugador
    int bonus;                     // puntos extra por la vida que queda (solo al ganar)
    int oleada;                    // modo infinito: número de la oleada actual
    int por_aparecer;              // modo infinito: monstruos de la oleada que faltan por salir
    unsigned int rng_estado;       // generador de números aleatorios de la partida
    int records[NUM_MODOS];        // mejor puntaje de cada modo
    int nuevo_record;              // 1 si esta partida batió el récord de su modo
    int inventario[INV_RANURAS];   // ITEM_* de cada ranura (Q, W, E, R); solo lo toca el hilo principal
    char aviso[64];                // mensaje temporal del inventario (también solo hilo principal)
    Uint32 aviso_hasta;            // SDL_GetTicks() hasta el que se muestra
    Uint32 ticks_inicio;
    Uint32 ticks_fin;

    // SDL
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *heroe_texture;
    SDL_Texture *slime_texture;
    SDL_Texture *esqueleto_texture;
    SDL_Texture *pocion_vida_texture;
    SDL_Texture *pocion_fuerza_texture;
    int cell_size;
    int running;                   // lo usa solo el hilo principal (loop de ventana)
    pthread_mutex_t render_mutex;
} DatosJuego;

typedef struct {
    DatosJuego *juego;
    int entity_id;
} ThreadData;

int calcular_distancia_manhattan(int x1, int y1, int x2, int y2) {
    return abs(x1 - x2) + abs(y1 - y2);
}

int get_grid_index(int x, int y, int width) {
    return y * width + x;
}

int coords_validas(int x, int y, int width, int height) {
    return x >= 0 && x < width && y >= 0 && y < height;
}

void print_safe(pthread_mutex_t *mutex, const char *format, ...) {
    va_list args;
    va_start(args, format);
    pthread_mutex_lock(mutex);
    vprintf(format, args);
    fflush(stdout);
    pthread_mutex_unlock(mutex);
    va_end(args);
}

// Lectura/escritura atómica de flags compartidos entre hilos
static int leer_flag(const int *p) {
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}

static void escribir_flag(int *p, int v) {
    __atomic_store_n(p, v, __ATOMIC_RELEASE);
}

// 1 mientras dure la poción de fuerza del héroe (la escribe el hilo principal; la leen el render y el hilo del héroe)
static int fuerza_activa(const Heroe *h) {
    Uint32 hasta = __atomic_load_n(&h->fuerza_hasta, __ATOMIC_ACQUIRE);
    return hasta != 0 && (Sint32)(hasta - SDL_GetTicks()) > 0;
}

// Duerme usec microsegundos en tramos cortos.
// Devuelve 0 si mientras tanto se pidió detener el juego (el hilo debe terminar).
static int dormir(DatosJuego *juego, int usec) {
    while (usec > 0) {
        if (leer_flag(&juego->detener)) return 0;
        int tramo = usec < SLEEP_SLICE ? usec : SLEEP_SLICE;
        usleep(tramo);
        usec -= tramo;
    }
    return !leer_flag(&juego->detener);
}

// Toma el mutex de una casilla, esperando mientras esté ocupada.
// Se rinde (devuelve 0) si el juego se detiene o si *marca llega a valor_abortar
// (por ejemplo, si la entidad murió mientras esperaba).
static int adquirir_casilla(DatosJuego *juego, int idx, const int *marca, int valor_abortar) {
    while (pthread_mutex_trylock(&juego->grid_mutexes[idx]) != 0) {
        if (leer_flag(&juego->detener) || leer_flag(marca) == valor_abortar) return 0;
        usleep(LOCK_RETRY_DELAY);
    }
    return 1;
}

void inicializar_heroe(Heroe *h, int id) {
    h->id = id;
    h->hp = 0;
    h->max_hp = 0;
    h->attack_damage = 0;
    h->attack_range = 0;
    h->current_x = 0;
    h->current_y = 0;
    h->start_coords.x = 0;
    h->start_coords.y = 0;
    h->path = NULL;
    h->path_length = 0;
    h->path_capacity = 0;
    h->current_path_index = 0;
    h->estado = MOVING;
    h->input_dx = 0;
    h->input_dy = 0;
    h->input_atacar = 0;
    h->input_tap_atacar = 0;
    h->input_tap_dir = 0;
    h->fuerza_hasta = 0;
    h->fx_frames = 0;
    h->fx_x = 0;
    h->fx_y = 0;
    pthread_mutex_init(&h->mutex, NULL);
}

void inicializar_monstruo(Monstruo *m, int id) {
    m->id = id;
    m->hp = 0;
    m->max_hp = 0;
    m->attack_damage = 0;
    m->vision_range = 0;
    m->attack_range = 0;
    m->current_x = 0;
    m->current_y = 0;
    m->start_coords.x = 0;
    m->start_coords.y = 0;
    m->estado = PASIVO;
    m->is_alive = 1;
    m->tipo = (id % 2 == 1) ? TIPO_SLIME : TIPO_ESQUELETO;
    m->puntos = (m->tipo == TIPO_SLIME) ? PUNTOS_SLIME : PUNTOS_ESQUELETO;
    m->hilo_activo = 0;
    m->terminado = 0;
    m->fx_frames = 0;
    m->fx_x = 0;
    m->fx_y = 0;
    pthread_mutex_init(&m->mutex, NULL);
}

void agregar_coordenada_path(Heroe *h, int x, int y) {
    if (h->path_length >= h->path_capacity) {
        h->path_capacity = (h->path_capacity == 0) ? 10 : h->path_capacity * 2;
        Coordenada *temp = (Coordenada*)realloc(h->path, h->path_capacity * sizeof(Coordenada));
        if (temp == NULL) {
            fprintf(stderr, "Error al asignar memoria para path\n");
            exit(EXIT_FAILURE);
        }
        h->path = temp;
    }
    h->path[h->path_length].x = x;
    h->path[h->path_length].y = y;
    h->path_length++;
}

// Marca que la entidad acaba de atacar a la casilla (tx, ty): el render dibuja una línea unos frames
static void fx_heroe(Heroe *h, int tx, int ty) {
    pthread_mutex_lock(&h->mutex);
    h->fx_frames = FX_FRAMES;
    h->fx_x = tx;
    h->fx_y = ty;
    pthread_mutex_unlock(&h->mutex);
}

static void fx_monstruo(Monstruo *m, int tx, int ty) {
    pthread_mutex_lock(&m->mutex);
    m->fx_frames = FX_FRAMES;
    m->fx_x = tx;
    m->fx_y = ty;
    pthread_mutex_unlock(&m->mutex);
}

// ---------------------------------------------------------------------------
// Texto: fuente bitmap de 5x7 incorporada (así no hace falta SDL_ttf)
// Solo mayúsculas, dígitos y unos pocos signos; las minúsculas se muestran en mayúscula.
// ---------------------------------------------------------------------------

static const char GLYPH_CHARS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:/-.! +";

static const unsigned char GLYPHS[][7] = {
    {0b01110, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001},  // A
    {0b11110, 0b10001, 0b10001, 0b11110, 0b10001, 0b10001, 0b11110},  // B
    {0b01110, 0b10001, 0b10000, 0b10000, 0b10000, 0b10001, 0b01110},  // C
    {0b11110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b11110},  // D
    {0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b11111},  // E
    {0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b10000},  // F
    {0b01110, 0b10001, 0b10000, 0b10111, 0b10001, 0b10001, 0b01111},  // G
    {0b10001, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001},  // H
    {0b01110, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110},  // I
    {0b00111, 0b00010, 0b00010, 0b00010, 0b00010, 0b10010, 0b01100},  // J
    {0b10001, 0b10010, 0b10100, 0b11000, 0b10100, 0b10010, 0b10001},  // K
    {0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b11111},  // L
    {0b10001, 0b11011, 0b10101, 0b10101, 0b10001, 0b10001, 0b10001},  // M
    {0b10001, 0b11001, 0b10101, 0b10011, 0b10001, 0b10001, 0b10001},  // N
    {0b01110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110},  // O
    {0b11110, 0b10001, 0b10001, 0b11110, 0b10000, 0b10000, 0b10000},  // P
    {0b01110, 0b10001, 0b10001, 0b10001, 0b10101, 0b10010, 0b01101},  // Q
    {0b11110, 0b10001, 0b10001, 0b11110, 0b10100, 0b10010, 0b10001},  // R
    {0b01111, 0b10000, 0b10000, 0b01110, 0b00001, 0b00001, 0b11110},  // S
    {0b11111, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100},  // T
    {0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110},  // U
    {0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01010, 0b00100},  // V
    {0b10001, 0b10001, 0b10001, 0b10101, 0b10101, 0b10101, 0b01010},  // W
    {0b10001, 0b10001, 0b01010, 0b00100, 0b01010, 0b10001, 0b10001},  // X
    {0b10001, 0b10001, 0b01010, 0b00100, 0b00100, 0b00100, 0b00100},  // Y
    {0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b10000, 0b11111},  // Z
    {0b01110, 0b10001, 0b10011, 0b10101, 0b11001, 0b10001, 0b01110},  // 0
    {0b00100, 0b01100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110},  // 1
    {0b01110, 0b10001, 0b00001, 0b00010, 0b00100, 0b01000, 0b11111},  // 2
    {0b11110, 0b00001, 0b00001, 0b01110, 0b00001, 0b00001, 0b11110},  // 3
    {0b00010, 0b00110, 0b01010, 0b10010, 0b11111, 0b00010, 0b00010},  // 4
    {0b11111, 0b10000, 0b11110, 0b00001, 0b00001, 0b10001, 0b01110},  // 5
    {0b00110, 0b01000, 0b10000, 0b11110, 0b10001, 0b10001, 0b01110},  // 6
    {0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b01000, 0b01000},  // 7
    {0b01110, 0b10001, 0b10001, 0b01110, 0b10001, 0b10001, 0b01110},  // 8
    {0b01110, 0b10001, 0b10001, 0b01111, 0b00001, 0b00010, 0b01100},  // 9
    {0b00000, 0b00100, 0b00100, 0b00000, 0b00100, 0b00100, 0b00000},  // :
    {0b00001, 0b00001, 0b00010, 0b00100, 0b01000, 0b10000, 0b10000},  // /
    {0b00000, 0b00000, 0b00000, 0b11111, 0b00000, 0b00000, 0b00000},  // -
    {0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b01100, 0b01100},  // .
    {0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00000, 0b00100},  // !
    {0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b00000},  // (espacio)
    {0b00000, 0b00100, 0b00100, 0b11111, 0b00100, 0b00100, 0b00000},  // +
};

static int ancho_texto(const char *texto, int escala) {
    int n = (int)strlen(texto);
    return n > 0 ? n * 6 * escala - escala : 0;
}

static void dibujar_texto(SDL_Renderer *r, int x, int y, int escala,
                          Uint8 cr, Uint8 cg, Uint8 cb, const char *texto) {
    SDL_SetRenderDrawColor(r, cr, cg, cb, 255);
    for (int i = 0; texto[i] != '\0'; i++) {
        char c = texto[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        const char *pos = strchr(GLYPH_CHARS, c);
        if (pos == NULL) continue;   // carácter sin dibujo: deja el espacio vacío
        int g = (int)(pos - GLYPH_CHARS);
        for (int fila = 0; fila < 7; fila++) {
            for (int col = 0; col < 5; col++) {
                if (GLYPHS[g][fila] & (1 << (4 - col))) {
                    SDL_Rect px = {x + (i * 6 + col) * escala, y + fila * escala, escala, escala};
                    SDL_RenderFillRect(r, &px);
                }
            }
        }
    }
}

static void dibujar_texto_centrado(SDL_Renderer *r, int y, int escala,
                                   Uint8 cr, Uint8 cg, Uint8 cb, const char *texto) {
    int x = (WINDOW_WIDTH - ancho_texto(texto, escala)) / 2;
    dibujar_texto(r, x, y, escala, cr, cg, cb, texto);
}

// ---------------------------------------------------------------------------
// Dibujo
// ---------------------------------------------------------------------------

static int contar_monstruos_vivos(DatosJuego *juego) {
    int vivos = 0;
    for (int i = 0; i < juego->monster_count; i++) {
        Monstruo *m = &juego->monstruos[i];
        pthread_mutex_lock(&m->mutex);
        if (m->is_alive) vivos++;
        pthread_mutex_unlock(&m->mutex);
    }
    return vivos;
}

void dibujar_grid(DatosJuego *juego) {
    int cs = juego->cell_size;

    // Fondo negro
    SDL_SetRenderDrawColor(juego->renderer, 20, 20, 30, 255);
    SDL_RenderClear(juego->renderer);

    // Dibujar líneas del grid
    SDL_SetRenderDrawColor(juego->renderer, 60, 60, 70, 255);

    // Líneas verticales
    for (int x = 0; x <= juego->grid_width; x++) {
        int px = OFFSET_X + x * cs;
        SDL_RenderDrawLine(juego->renderer, px, OFFSET_Y,
                          px, OFFSET_Y + juego->grid_height * cs);
    }

    // Líneas horizontales
    for (int y = 0; y <= juego->grid_height; y++) {
        int py = OFFSET_Y + y * cs;
        SDL_RenderDrawLine(juego->renderer, OFFSET_X, py,
                          OFFSET_X + juego->grid_width * cs, py);
    }
}

// Casillas al alcance del ataque del jugador, en amarillo translúcido
void dibujar_rango_jugador(DatosJuego *juego) {
    if (juego->modo_demo || juego->hero_count == 0 || juego->resultado != EN_CURSO) return;

    Heroe *h = &juego->heroes[0];
    pthread_mutex_lock(&h->mutex);
    int x = h->current_x;
    int y = h->current_y;
    int rango = h->attack_range;
    int estado = h->estado;
    pthread_mutex_unlock(&h->mutex);

    if (estado == DEAD) return;

    int cs = juego->cell_size;
    SDL_SetRenderDrawColor(juego->renderer, 255, 230, 60, 28);
    for (int dx = -rango; dx <= rango; dx++) {
        int resto = rango - abs(dx);
        for (int dy = -resto; dy <= resto; dy++) {
            int cx = x + dx;
            int cy = y + dy;
            if (!coords_validas(cx, cy, juego->grid_width, juego->grid_height)) continue;
            SDL_Rect celda = {OFFSET_X + cx * cs + 1, OFFSET_Y + cy * cs + 1, cs - 1, cs - 1};
            SDL_RenderFillRect(juego->renderer, &celda);
        }
    }
}

// ---------------------------------------------------------------------------
// Sprites de los monstruos (pixel art de 16x16 dibujado con letras, sin archivos de imagen)
// '.' = transparente; las demás letras se buscan en la paleta de cada sprite
// ---------------------------------------------------------------------------

typedef struct {
    char letra;
    Uint8 r, g, b;
} ColorSprite;

static const char *SPRITE_SLIME[SPRITE_SIZE] = {
    "................",
    "................",
    "................",
    "................",
    "......kkkk......",
    "....kkggggkk....",
    "...kgllggllgk...",
    "..kgglgggglggk..",
    "..kgwpggggpwgk..",
    ".kggppggggppggk.",
    ".kgggggkkgggggk.",
    ".kggggggggggggk.",
    ".kddggggggggddk.",
    ".kddddggggddddk.",
    "..kkkkkkkkkkkk..",
    "................",
};

static const ColorSprite PALETA_SLIME[] = {
    {'k', 20, 70, 40},     // contorno
    {'g', 90, 200, 90},    // cuerpo
    {'l', 190, 255, 170},  // brillo
    {'d', 55, 150, 70},    // sombra
    {'w', 255, 255, 255},  // brillo del ojo
    {'p', 15, 25, 20},     // ojo
    {0, 0, 0, 0}
};

static const char *SPRITE_ESQUELETO[SPRITE_SIZE] = {
    "................",
    "....kkkkkkkk....",
    "...kbbbbbbbbk...",
    "..kbbbbbbbbbbk..",
    "..kbeebbbbeebk..",
    "..kbeebbbbeebk..",
    "..kbbbbkkbbbbk..",
    "...kbkbkkbkbk...",
    "....kkkbbkkk....",
    ".kkkkbbbbbbkkkk.",
    "kbbkbkkbbkkbkbbk",
    "kbkkbbbbbbbbkkbk",
    ".kk.kkkbbkkk.kk.",
    "....kbbbbbbk....",
    "...kbbkkkkbbk...",
    "...kkkk..kkkk...",
};

static const ColorSprite PALETA_ESQUELETO[] = {
    {'k', 35, 35, 50},     // contorno
    {'b', 232, 226, 205},  // hueso
    {'e', 15, 15, 25},     // cuencas de los ojos
    {0, 0, 0, 0}
};

// Poción: el mismo frasco con dos paletas (vida = rojo, fuerza = naranja)
static const char *SPRITE_POCION[SPRITE_SIZE] = {
    "......kkkk......",
    ".....kcccck.....",
    ".....kcccck.....",
    "......kggk......",
    "......kggk......",
    ".....kkkkkk.....",
    "....kggggggk....",
    "...kggggggggk...",
    "..kpplpppppppk..",
    "..kplppppppppk..",
    "..kplppppppppk..",
    "..kpppppppdddk..",
    "..kpppppppdddk..",
    "...kppppppddk...",
    "....kpppppdk....",
    ".....kkkkkk.....",
};

static const ColorSprite PALETA_POCION_VIDA[] = {
    {'k', 70, 20, 30},     // contorno
    {'c', 150, 100, 60},   // corcho
    {'g', 190, 215, 230},  // vidrio
    {'p', 225, 50, 65},    // líquido
    {'l', 255, 170, 170},  // brillo
    {'d', 160, 25, 45},    // sombra
    {0, 0, 0, 0}
};

static const ColorSprite PALETA_POCION_FUERZA[] = {
    {'k', 80, 50, 10},
    {'c', 150, 100, 60},
    {'g', 190, 215, 230},
    {'p', 240, 170, 40},
    {'l', 255, 230, 150},
    {'d', 190, 110, 20},
    {0, 0, 0, 0}
};

// Convierte un sprite de letras en una textura (devuelve NULL si falla)
static SDL_Texture *crear_textura_sprite(SDL_Renderer *renderer, const char *const *filas,
                                         const ColorSprite *paleta) {
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, SPRITE_SIZE, SPRITE_SIZE, 32,
                                                    SDL_PIXELFORMAT_RGBA32);
    if (!s) return NULL;
    SDL_FillRect(s, NULL, SDL_MapRGBA(s->format, 0, 0, 0, 0));
    for (int y = 0; y < SPRITE_SIZE; y++) {
        Uint32 *fila = (Uint32 *)((Uint8 *)s->pixels + y * s->pitch);
        for (int x = 0; x < SPRITE_SIZE; x++) {
            for (int i = 0; paleta[i].letra != 0; i++) {
                if (paleta[i].letra == filas[y][x]) {
                    fila[x] = SDL_MapRGBA(s->format, paleta[i].r, paleta[i].g, paleta[i].b, 255);
                    break;
                }
            }
        }
    }
    SDL_Texture *t = SDL_CreateTextureFromSurface(renderer, s);
    SDL_FreeSurface(s);
    if (t) SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    return t;
}

// Dibuja un monstruo dentro de 'celda' con una animación sencilla:
// el slime rebota (se aplasta y se estira) y el esqueleto se balancea.
// 'fase' desfasa la animación para que no se muevan todos al mismo tiempo.
static void dibujar_sprite_monstruo(DatosJuego *juego, int tipo, int fase, int alerta, SDL_Rect celda) {
    SDL_Renderer *r = juego->renderer;
    SDL_Texture *tex = (tipo == TIPO_ESQUELETO) ? juego->esqueleto_texture : juego->slime_texture;

    if (tex == NULL) {
        // Sin textura: cuadrado rojo como antes
        SDL_SetRenderDrawColor(r, alerta ? 255 : 200, alerta ? 80 : 50, alerta ? 80 : 50, 255);
        SDL_RenderFillRect(r, &celda);
        return;
    }

    int u = celda.h / SPRITE_SIZE;           // tamaño de "un píxel" del sprite en pantalla
    if (u < 1) u = 1;
    int paso = (int)((SDL_GetTicks() / (alerta ? 120 : 260) + fase) % 4);

    SDL_Rect dst = celda;
    if (tipo == TIPO_SLIME) {
        static const int aplaste[4] = {0, 1, 2, 1};
        int a = aplaste[paso] * u;
        dst.h -= a;                          // más bajo...
        dst.w += a;                          // ...y más ancho, siempre apoyado en el suelo
        dst.x -= a / 2;
        dst.y += a;
    } else {
        dst.y -= (paso % 2) * u;             // pequeño salto de un píxel
    }

    // En alerta el monstruo se tiñe de rojo
    SDL_SetTextureColorMod(tex, 255, alerta ? 110 : 255, alerta ? 110 : 255);
    SDL_RenderCopy(r, tex, NULL, &dst);

    // Esqueleto en alerta: ojos rojos brillantes dentro de las cuencas
    if (tipo == TIPO_ESQUELETO && alerta) {
        SDL_SetRenderDrawColor(r, 255, 40, 40, 255);
        int ex[2] = {4, 10};
        for (int i = 0; i < 2; i++) {
            SDL_Rect ojo = {dst.x + ex[i] * dst.w / SPRITE_SIZE, dst.y + 4 * dst.h / SPRITE_SIZE,
                            2 * dst.w / SPRITE_SIZE, 2 * dst.h / SPRITE_SIZE};
            SDL_RenderFillRect(r, &ojo);
        }
    }
}

void dibujar_barra_hp(DatosJuego *juego, int px, int py, int hp, int max_hp) {
    if (max_hp <= 0) return;
    if (hp < 0) hp = 0;

    int cs = juego->cell_size;
    int pad = cs / 10 > 0 ? cs / 10 : 1;
    int alto = cs / 10 > 2 ? cs / 10 : 2;
    int ancho = cs - 2 * pad;
    int bar_width = (int)((float)ancho * hp / max_hp);

    // Fondo rojo
    SDL_Rect hp_bg = {px + pad, py + cs - pad - alto, ancho, alto};
    SDL_SetRenderDrawColor(juego->renderer, 100, 0, 0, 255);
    SDL_RenderFillRect(juego->renderer, &hp_bg);

    // HP actual (verde)
    SDL_Rect hp_bar = {px + pad, py + cs - pad - alto, bar_width, alto};
    SDL_SetRenderDrawColor(juego->renderer, 0, 255, 0, 255);
    SDL_RenderFillRect(juego->renderer, &hp_bar);
}

// Línea corta entre dos casillas, para ver quién ataca a quién
static void dibujar_linea_ataque(DatosJuego *juego, int x1, int y1, int x2, int y2,
                                 Uint8 r, Uint8 g, Uint8 b) {
    int cs = juego->cell_size;
    int ax = OFFSET_X + x1 * cs + cs / 2;
    int ay = OFFSET_Y + y1 * cs + cs / 2;
    int bx = OFFSET_X + x2 * cs + cs / 2;
    int by = OFFSET_Y + y2 * cs + cs / 2;
    SDL_SetRenderDrawColor(juego->renderer, r, g, b, 255);
    for (int d = -1; d <= 1; d++) {
        SDL_RenderDrawLine(juego->renderer, ax + d, ay, bx + d, by);
        SDL_RenderDrawLine(juego->renderer, ax, ay + d, bx, by + d);
    }
}

void dibujar_heroe(DatosJuego *juego, Heroe *h, int es_jugador) {
    pthread_mutex_lock(&h->mutex);
    int x = h->current_x;
    int y = h->current_y;
    int hp = h->hp;
    int max_hp = h->max_hp;
    int estado = h->estado;
    int fx_frames = h->fx_frames;
    int fx_x = h->fx_x;
    int fx_y = h->fx_y;
    if (h->fx_frames > 0) h->fx_frames--;
    pthread_mutex_unlock(&h->mutex);

    if (estado == DEAD) return;

    int cs = juego->cell_size;
    int px = OFFSET_X + x * cs;
    int py = OFFSET_Y + y * cs;

    // Si la imagen cabe en la casilla se dibuja a su tamaño real (1:1), sin estirarla ni encogerla,
    // que es lo que la dejaba borrosa. Si la casilla es más chica, se reduce con suavizado.
    int lado = cs - 2;
    int tam_real = 0;
    if (juego->heroe_texture) {
        SDL_QueryTexture(juego->heroe_texture, NULL, NULL, &tam_real, NULL);
    }
    int exacto = (tam_real > 0 && lado >= tam_real);
    if (exacto) lado = tam_real;
    SDL_Rect rect = {px + (cs - lado) / 2, py + (cs - lado) / 2, lado, lado};
    if (juego->heroe_texture) {
        // Dibujar la imagen del héroe
#if SDL_VERSION_ATLEAST(2, 0, 12)
        SDL_SetTextureScaleMode(juego->heroe_texture, exacto ? SDL_ScaleModeNearest : SDL_ScaleModeLinear);
#endif
        SDL_RenderCopy(juego->renderer, juego->heroe_texture, NULL, &rect);
    } else {
        // Sin sprite: cuadrado azul
        SDL_SetRenderDrawColor(juego->renderer, 60, 120, 255, 255);
        SDL_RenderFillRect(juego->renderer, &rect);
    }

    // El héroe que controla el jugador lleva un marco celeste
    // (naranja mientras dura la poción de fuerza)
    if (es_jugador) {
        SDL_Rect marco = {px + 1, py + 1, cs - 2, cs - 2};
        if (fuerza_activa(h)) SDL_SetRenderDrawColor(juego->renderer, 255, 170, 40, 255);
        else SDL_SetRenderDrawColor(juego->renderer, 0, 255, 255, 255);
        SDL_RenderDrawRect(juego->renderer, &marco);
        SDL_Rect marco2 = {px + 2, py + 2, cs - 4, cs - 4};
        if (fuerza_activa(h)) SDL_RenderDrawRect(juego->renderer, &marco2);
    }

    dibujar_barra_hp(juego, px, py, hp, max_hp);

    if (fx_frames > 0) {
        dibujar_linea_ataque(juego, x, y, fx_x, fx_y, 255, 230, 60);
    }
}

void dibujar_monstruo(DatosJuego *juego, Monstruo *m) {
    pthread_mutex_lock(&m->mutex);
    int x = m->current_x;
    int y = m->current_y;
    int hp = m->hp;
    int max_hp = m->max_hp;
    int is_alive = m->is_alive;
    int estado = m->estado;
    int fx_frames = m->fx_frames;
    int fx_x = m->fx_x;
    int fx_y = m->fx_y;
    if (m->fx_frames > 0) m->fx_frames--;
    pthread_mutex_unlock(&m->mutex);

    if (!is_alive) return;

    int cs = juego->cell_size;
    int pad = cs / 10 > 0 ? cs / 10 : 1;
    int px = OFFSET_X + x * cs;
    int py = OFFSET_Y + y * cs;

    // Sprite según el tipo; en alerta se tiñe de rojo. tipo e id no cambian durante la partida.
    SDL_Rect rect = {px + pad, py + pad, cs - 2 * pad, cs - 2 * pad};
    dibujar_sprite_monstruo(juego, m->tipo, m->id, estado == ALERTA, rect);

    dibujar_barra_hp(juego, px, py, hp, max_hp);

    if (fx_frames > 0) {
        dibujar_linea_ataque(juego, x, y, fx_x, fx_y, 255, 130, 40);
    }
}

// Las 4 ranuras del inventario (abajo a la derecha), con su tecla y el objeto que guardan
static void dibujar_inventario(DatosJuego *juego) {
    SDL_Renderer *r = juego->renderer;
    const int lado = 44;
    const int sep = 8;
    int total = INV_RANURAS * lado + (INV_RANURAS - 1) * sep;
    int x0 = WINDOW_WIDTH - OFFSET_X - total;
    int y0 = WINDOW_HEIGHT - lado - 4;

    for (int i = 0; i < INV_RANURAS; i++) {
        int item = juego->inventario[i];
        SDL_Rect caja = {x0 + i * (lado + sep), y0, lado, lado};

        SDL_SetRenderDrawColor(r, 26, 26, 42, 255);
        SDL_RenderFillRect(r, &caja);
        if (item != ITEM_NINGUNO) SDL_SetRenderDrawColor(r, ITEMS[item].r, ITEMS[item].g, ITEMS[item].b, 255);
        else SDL_SetRenderDrawColor(r, 70, 70, 95, 255);
        SDL_RenderDrawRect(r, &caja);

        if (item != ITEM_NINGUNO) {
            SDL_Texture *tex = (item == ITEM_POCION_FUERZA) ? juego->pocion_fuerza_texture
                                                           : juego->pocion_vida_texture;
            SDL_Rect icono = {caja.x + 10, caja.y + 10, 32, 32};
            if (tex) {
                SDL_RenderCopy(r, tex, NULL, &icono);
            } else {
                SDL_SetRenderDrawColor(r, ITEMS[item].r, ITEMS[item].g, ITEMS[item].b, 255);
                SDL_RenderFillRect(r, &icono);
            }
        }

        char tecla[2] = {TECLAS_INVENTARIO[i], '\0'};
        Uint8 gris = (item != ITEM_NINGUNO) ? 235 : 110;
        dibujar_texto(r, caja.x + 4, caja.y + 4, 2, gris, gris, gris, tecla);
    }

    // Poción de fuerza activa: segundos que quedan
    if (juego->hero_count > 0 && fuerza_activa(&juego->heroes[0])) {
        Uint32 hasta = __atomic_load_n(&juego->heroes[0].fuerza_hasta, __ATOMIC_ACQUIRE);
        int seg = (int)(((Sint32)(hasta - SDL_GetTicks()) + 999) / 1000);
        char texto[32];
        snprintf(texto, sizeof(texto), "FUERZA X%d: %dS", FUERZA_MULT, seg);
        dibujar_texto(r, x0 + total - ancho_texto(texto, 2), y0 - 20, 2, 255, 170, 40, texto);
    }
}

// Barra superior (vida del héroe, monstruos, tiempo) y ayuda de controles abajo
void dibujar_hud(DatosJuego *juego) {
    SDL_Renderer *r = juego->renderer;
    char texto[64];

    if (juego->hero_count > 0) {
        Heroe *h = &juego->heroes[0];
        pthread_mutex_lock(&h->mutex);
        int hp = h->hp;
        int max_hp = h->max_hp;
        pthread_mutex_unlock(&h->mutex);
        if (hp < 0) hp = 0;

        dibujar_texto(r, OFFSET_X, 14, 2, 230, 230, 240, "HEROE 1");

        // Barra de vida: verde > 50 %, amarilla > 25 %, roja el resto
        int bx = OFFSET_X + 110;
        int bw = 220;
        SDL_Rect fondo = {bx, 10, bw, 22};
        SDL_SetRenderDrawColor(r, 70, 20, 20, 255);
        SDL_RenderFillRect(r, &fondo);
        if (max_hp > 0) {
            SDL_Rect vida = {bx, 10, bw * hp / max_hp, 22};
            if (hp * 100 > max_hp * 50) SDL_SetRenderDrawColor(r, 60, 200, 80, 255);
            else if (hp * 100 > max_hp * 25) SDL_SetRenderDrawColor(r, 230, 190, 40, 255);
            else SDL_SetRenderDrawColor(r, 220, 60, 60, 255);
            SDL_RenderFillRect(r, &vida);
        }
        SDL_SetRenderDrawColor(r, 200, 200, 210, 255);
        SDL_RenderDrawRect(r, &fondo);

        snprintf(texto, sizeof(texto), "%d/%d", hp, max_hp);
        dibujar_texto(r, bx + bw + 14, 14, 2, 230, 230, 240, texto);
    }

    if (juego->modo == MODO_INFINITO) {
        snprintf(texto, sizeof(texto), "OLEADA: %d  VIVOS: %d", juego->oleada, contar_monstruos_vivos(juego));
    } else {
        snprintf(texto, sizeof(texto), "MONSTRUOS: %d/%d",
                 contar_monstruos_vivos(juego), juego->monster_count);
    }
    dibujar_texto(r, 500, 14, 2, 255, 120, 120, texto);

    if (!juego->modo_demo) {
        snprintf(texto, sizeof(texto), "PUNTOS: %d", __atomic_load_n(&juego->puntaje, __ATOMIC_RELAXED));
        dibujar_texto(r, 760, 14, 2, 255, 200, 70, texto);
    }

    Uint32 fin = (juego->resultado == EN_CURSO) ? SDL_GetTicks() : juego->ticks_fin;
    snprintf(texto, sizeof(texto), "TIEMPO: %u", (unsigned)((fin - juego->ticks_inicio) / 1000));
    dibujar_texto(r, 980, 14, 2, 200, 200, 210, texto);

    // El modo fácil es el tutorial: una línea de ayuda extra
    if (juego->modo == MODO_FACIL && juego->resultado == EN_CURSO) {
        dibujar_texto(r, OFFSET_X, WINDOW_HEIGHT - 64, 2, 255, 220, 120,
                      "TUTORIAL: ACERCATE A UN MONSTRUO Y ATACA CON ESPACIO. EL AREA AMARILLA ES TU ALCANCE");
    }

    const char *ayuda = juego->modo_demo
        ? "MODO DEMO   ESC: SALIR"
        : "FLECHAS: MOVER   ESPACIO: ATACAR   Q W E R: OBJETOS   ESC: SALIR";
    dibujar_texto(r, OFFSET_X, WINDOW_HEIGHT - 28, 2, 140, 140, 155, ayuda);

    if (!juego->modo_demo) {
        dibujar_inventario(juego);

        // Mensaje temporal (objeto nuevo, poción usada...)
        if (juego->resultado == EN_CURSO && juego->aviso[0] != '\0'
            && (Sint32)(juego->aviso_hasta - SDL_GetTicks()) > 0) {
            int ancho = ancho_texto(juego->aviso, 3);
            SDL_Rect fondo = {(WINDOW_WIDTH - ancho) / 2 - 16, 60, ancho + 32, 44};
            SDL_SetRenderDrawColor(r, 0, 0, 0, 190);
            SDL_RenderFillRect(r, &fondo);
            SDL_SetRenderDrawColor(r, 255, 200, 70, 255);
            SDL_RenderDrawRect(r, &fondo);
            dibujar_texto_centrado(r, 60 + 12, 3, 255, 220, 120, juego->aviso);
        }
    }
}

// Cartel de fin de partida sobre el mapa
void dibujar_pantalla_final(DatosJuego *juego) {
    if (juego->resultado == EN_CURSO) return;
    SDL_Renderer *r = juego->renderer;

    SDL_SetRenderDrawColor(r, 0, 0, 0, 170);
    SDL_Rect todo = {0, 0, WINDOW_WIDTH, WINDOW_HEIGHT};
    SDL_RenderFillRect(r, &todo);

    const char *titulo;
    Uint8 cr, cg, cb;
    if (juego->resultado == VICTORIA) {
        titulo = "VICTORIA";
        cr = 70; cg = 220; cb = 100;
    } else if (juego->resultado == DERROTA) {
        titulo = (juego->modo == MODO_INFINITO) ? "FIN DEL JUEGO" : "DERROTA";
        cr = 230; cg = 60; cb = 60;
    } else {
        titulo = "HEROES A SALVO";
        cr = 230; cg = 200; cb = 60;
    }
    dibujar_texto_centrado(r, 170, 10, cr, cg, cb, titulo);

    char texto[64];
    int y = 290;

    if (juego->modo >= 0) {
        snprintf(texto, sizeof(texto), "MODO: %s", MODOS[juego->modo].nombre);
        dibujar_texto_centrado(r, y, 3, 255, 170, 50, texto);
        y += 38;
    }

    if (juego->modo == MODO_INFINITO) {
        snprintf(texto, sizeof(texto), "OLEADA ALCANZADA: %d", juego->oleada);
        dibujar_texto_centrado(r, y, 3, 230, 230, 240, texto);
        y += 38;
    }

    int derrotados = juego->modo >= 0 ? juego->bajas
                                      : juego->monster_count - contar_monstruos_vivos(juego);
    if (juego->modo >= 0 && juego->modo != MODO_INFINITO) {
        snprintf(texto, sizeof(texto), "MONSTRUOS DERROTADOS: %d/%d", derrotados, juego->monster_count);
    } else {
        snprintf(texto, sizeof(texto), "MONSTRUOS DERROTADOS: %d", derrotados);
    }
    dibujar_texto_centrado(r, y, 3, 230, 230, 240, texto);
    y += 38;

    if (!juego->modo_demo) {
        snprintf(texto, sizeof(texto), "PUNTOS: %d", juego->puntaje);
        dibujar_texto_centrado(r, y, 3, 230, 230, 240, texto);
        y += 38;

        if (juego->bonus > 0) {
            snprintf(texto, sizeof(texto), "BONUS POR VIDA: +%d", juego->bonus);
            dibujar_texto_centrado(r, y, 3, 120, 220, 140, texto);
            y += 38;
        }

        snprintf(texto, sizeof(texto), "TOTAL: %d", juego->puntaje + juego->bonus);
        dibujar_texto_centrado(r, y, 5, 255, 200, 70, texto);
        y += 56;

        if (juego->modo >= 0) {
            if (juego->nuevo_record) {
                dibujar_texto_centrado(r, y, 3, 255, 120, 220, "NUEVO RECORD!");
            } else {
                snprintf(texto, sizeof(texto), "RECORD: %d", juego->records[juego->modo]);
                dibujar_texto_centrado(r, y, 3, 180, 180, 195, texto);
            }
            y += 38;
        }
    }

    snprintf(texto, sizeof(texto), "TIEMPO: %u S", (unsigned)((juego->ticks_fin - juego->ticks_inicio) / 1000));
    dibujar_texto_centrado(r, y, 3, 180, 180, 195, texto);

    dibujar_texto_centrado(r, 640, 3, 180, 180, 195, "R: JUGAR DE NUEVO");
    dibujar_texto_centrado(r, 676, 3, 180, 180, 195, "M: MENU");
    dibujar_texto_centrado(r, 712, 3, 180, 180, 195, "ESC: SALIR");
}

// Rectángulo del botón JUGAR (lo usan tanto el dibujo como el clic del mouse)
static SDL_Rect rect_boton_jugar(void) {
    SDL_Rect r = {(WINDOW_WIDTH - 360) / 2, 430, 360, 80};
    return r;
}

static int punto_en_rect(const SDL_Rect *r, int x, int y) {
    return x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h;
}

// Rectángulo de cada opción de la pantalla de modos (lo usan el dibujo y el mouse)
static SDL_Rect rect_modo(int i) {
    SDL_Rect r = {(WINDOW_WIDTH - 700) / 2, 190 + i * 120, 700, 100};
    return r;
}

void dibujar_modos(DatosJuego *juego) {
    SDL_Renderer *r = juego->renderer;

    SDL_SetRenderDrawColor(r, 14, 14, 24, 255);
    SDL_RenderClear(r);

    dibujar_texto_centrado(r, 70, 8, 255, 170, 50, "ELIGE EL MODO");

    for (int i = 0; i < NUM_MODOS; i++) {
        SDL_Rect caja = rect_modo(i);
        int elegido = (i == juego->seleccion_modo);

        if (elegido) SDL_SetRenderDrawColor(r, 34, 72, 46, 255);
        else SDL_SetRenderDrawColor(r, 26, 26, 42, 255);
        SDL_RenderFillRect(r, &caja);

        if (elegido) SDL_SetRenderDrawColor(r, 110, 220, 130, 255);
        else SDL_SetRenderDrawColor(r, 70, 70, 95, 255);
        SDL_RenderDrawRect(r, &caja);
        if (elegido) {
            SDL_Rect borde2 = {caja.x + 1, caja.y + 1, caja.w - 2, caja.h - 2};
            SDL_RenderDrawRect(r, &borde2);
        }

        Uint8 base = elegido ? 235 : 150;
        dibujar_texto(r, caja.x + 30, caja.y + 18, 5, base, base, base, MODOS[i].nombre);
        dibujar_texto(r, caja.x + 30, caja.y + 68, 2, elegido ? 200 : 110, elegido ? 200 : 110,
                      elegido ? 215 : 125, MODOS[i].detalle);

        char texto[32];
        snprintf(texto, sizeof(texto), "RECORD: %d", juego->records[i]);
        dibujar_texto(r, caja.x + caja.w - 30 - ancho_texto(texto, 2), caja.y + 22, 2,
                      255, 200, 70, texto);
        snprintf(texto, sizeof(texto), "PUNTOS X%d", MODOS[i].mult_puntos);
        dibujar_texto(r, caja.x + caja.w - 30 - ancho_texto(texto, 2), caja.y + 66, 2,
                      elegido ? 200 : 110, elegido ? 200 : 110, elegido ? 215 : 125, texto);
    }

    dibujar_texto_centrado(r, WINDOW_HEIGHT - 50, 2, 140, 140, 155,
                           "ARRIBA/ABAJO: ELEGIR    ENTER O CLIC: JUGAR    ESC: VOLVER");
}

void dibujar_menu(DatosJuego *juego) {
    SDL_Renderer *r = juego->renderer;

    SDL_SetRenderDrawColor(r, 14, 14, 24, 255);
    SDL_RenderClear(r);

    // Decoración: el héroe al centro y un monstruo a cada lado
    SDL_Rect heroe = {(WINDOW_WIDTH - 96) / 2, 70, 96, 96};
    if (juego->heroe_texture) {
        SDL_RenderCopy(r, juego->heroe_texture, NULL, &heroe);
    } else {
        SDL_SetRenderDrawColor(r, 60, 120, 255, 255);
        SDL_RenderFillRect(r, &heroe);
    }
    SDL_Rect slime = {WINDOW_WIDTH / 2 - 266, 86, 80, 80};
    SDL_Rect esqueleto = {WINDOW_WIDTH / 2 + 186, 86, 80, 80};
    dibujar_sprite_monstruo(juego, TIPO_SLIME, 0, 0, slime);
    dibujar_sprite_monstruo(juego, TIPO_ESQUELETO, 1, 0, esqueleto);

    // Título grande con sombra
    const char *titulo = "SCRIPT FURY";
    int escala = 14;
    int tx = (WINDOW_WIDTH - ancho_texto(titulo, escala)) / 2;
    dibujar_texto(r, tx + 8, 218, escala, 110, 25, 25, titulo);      // sombra
    dibujar_texto(r, tx, 210, escala, 255, 170, 50, titulo);
    SDL_Rect subrayado = {tx, 330, ancho_texto(titulo, escala), 6};
    SDL_SetRenderDrawColor(r, 255, 170, 50, 255);
    SDL_RenderFillRect(r, &subrayado);

    // Botón JUGAR (se ilumina al pasar el mouse)
    int mx, my;
    SDL_GetMouseState(&mx, &my);
    SDL_Rect boton = rect_boton_jugar();
    int sobre = punto_en_rect(&boton, mx, my);
    SDL_SetRenderDrawColor(r, sobre ? 50 : 34, sobre ? 105 : 72, sobre ? 62 : 46, 255);
    SDL_RenderFillRect(r, &boton);
    SDL_SetRenderDrawColor(r, 110, 220, 130, 255);
    SDL_RenderDrawRect(r, &boton);
    SDL_Rect borde2 = {boton.x + 1, boton.y + 1, boton.w - 2, boton.h - 2};
    SDL_RenderDrawRect(r, &borde2);
    const char *texto_jugar = "JUGAR";
    int ancho_jugar = ancho_texto(texto_jugar, 6);
    dibujar_texto(r, boton.x + (boton.w - ancho_jugar) / 2, boton.y + (boton.h - 42) / 2, 6,
                  235, 255, 240, texto_jugar);

    // OPCIONES: por ahora solo texto apagado, sin caja y sin acción
    dibujar_texto_centrado(r, 548, 4, 85, 85, 100, "OPCIONES");
    dibujar_texto_centrado(r, 592, 2, 70, 70, 85, "PROXIMAMENTE");

    dibujar_texto_centrado(r, WINDOW_HEIGHT - 50, 2, 140, 140, 155,
                           "ENTER O CLIC: JUGAR    ESC: SALIR");
}

void renderizar_juego(DatosJuego *juego) {
    pthread_mutex_lock(&juego->render_mutex);

    if (juego->pantalla == PANTALLA_MENU) {
        dibujar_menu(juego);
        SDL_RenderPresent(juego->renderer);
        pthread_mutex_unlock(&juego->render_mutex);
        return;
    }

    if (juego->pantalla == PANTALLA_MODOS) {
        dibujar_modos(juego);
        SDL_RenderPresent(juego->renderer);
        pthread_mutex_unlock(&juego->render_mutex);
        return;
    }

    dibujar_grid(juego);
    dibujar_rango_jugador(juego);

    // Dibujar todos los monstruos
    for (int i = 0; i < juego->monster_count; i++) {
        dibujar_monstruo(juego, &juego->monstruos[i]);
    }

    // Dibujar todos los héroes
    for (int i = 0; i < juego->hero_count; i++) {
        dibujar_heroe(juego, &juego->heroes[i], i == 0 && !juego->modo_demo);
    }

    dibujar_hud(juego);
    dibujar_pantalla_final(juego);

    SDL_RenderPresent(juego->renderer);

    pthread_mutex_unlock(&juego->render_mutex);
}

int inicializar_sdl(DatosJuego *juego) {
    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        fprintf(stderr, "Error SDL_Init: %s\n", SDL_GetError());
        return 0;
    }

    // Inicializar SDL_image
    int imgFlags = IMG_INIT_PNG;
    if (!(IMG_Init(imgFlags) & imgFlags)) {
        fprintf(stderr, "Error SDL_image Init: %s\n", IMG_GetError());
        return 0;
    }

    // Tamaño de casilla: el máximo que quepa en la ventana (hasta CELL_SIZE)
    int max_w = (WINDOW_WIDTH - 2 * OFFSET_X) / juego->grid_width;
    int max_h = (WINDOW_HEIGHT - 2 * OFFSET_Y) / juego->grid_height;
    int cs = CELL_SIZE;
    if (max_w < cs) cs = max_w;
    if (max_h < cs) cs = max_h;
    if (cs < MIN_CELL_SIZE) {
        fprintf(stderr, "El grid de %dx%d es demasiado grande para la ventana\n",
                juego->grid_width, juego->grid_height);
        return 0;
    }
    juego->cell_size = cs;

    juego->window = SDL_CreateWindow(
        "Script-Fury",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        WINDOW_WIDTH,
        WINDOW_HEIGHT,
        SDL_WINDOW_SHOWN
    );

    if (!juego->window) {
        fprintf(stderr, "Error al crear ventana: %s\n", SDL_GetError());
        return 0;
    }

    juego->renderer = SDL_CreateRenderer(juego->window, -1, SDL_RENDERER_ACCELERATED);
    if (!juego->renderer) {
        // Sin aceleración por hardware (VM, servidor remoto, etc.): usar el renderer por software
        juego->renderer = SDL_CreateRenderer(juego->window, -1, SDL_RENDERER_SOFTWARE);
    }

    if (!juego->renderer) {
        fprintf(stderr, "Error al crear renderer: %s\n", SDL_GetError());
        return 0;
    }

    // SDL activa por defecto la entrada de texto; con un método de entrada (IBus, fcitx) activo
    // puede demorar o tragarse teclas. El juego solo necesita teclas, no texto.
    SDL_StopTextInput();

    // Permite dibujar rectángulos translúcidos (rango de ataque, pantalla final)
    SDL_SetRenderDrawBlendMode(juego->renderer, SDL_BLENDMODE_BLEND);

    // Cargar la imagen del héroe: primero junto al ejecutable, luego en el directorio actual
    SDL_Surface *surface = NULL;
    char *base = SDL_GetBasePath();
    if (base) {
        char ruta[1024];
        snprintf(ruta, sizeof(ruta), "%sheroe.png", base);
        surface = IMG_Load(ruta);
        SDL_free(base);
    }
    if (!surface) {
        surface = IMG_Load("heroe.png");
    }

    if (surface) {
        juego->heroe_texture = SDL_CreateTextureFromSurface(juego->renderer, surface);
        SDL_FreeSurface(surface);
        if (!juego->heroe_texture) {
            fprintf(stderr, "Aviso: no se pudo crear la textura del héroe (%s); se usará un cuadrado azul\n",
                    SDL_GetError());
        }
    } else {
        fprintf(stderr, "Aviso: no se pudo cargar heroe.png (%s); se usará un cuadrado azul\n",
                IMG_GetError());
    }

    // Sprites de los monstruos (si fallan, dibujar_sprite_monstruo usa un cuadrado rojo)
    juego->slime_texture = crear_textura_sprite(juego->renderer, SPRITE_SLIME, PALETA_SLIME);
    juego->esqueleto_texture = crear_textura_sprite(juego->renderer, SPRITE_ESQUELETO, PALETA_ESQUELETO);
    if (!juego->slime_texture || !juego->esqueleto_texture) {
        fprintf(stderr, "Aviso: no se pudieron crear los sprites de los monstruos (%s)\n", SDL_GetError());
    }

    // Pociones del inventario (si fallan, la ranura se dibuja como un cuadrado de color)
    juego->pocion_vida_texture = crear_textura_sprite(juego->renderer, SPRITE_POCION, PALETA_POCION_VIDA);
    juego->pocion_fuerza_texture = crear_textura_sprite(juego->renderer, SPRITE_POCION, PALETA_POCION_FUERZA);
    if (!juego->pocion_vida_texture || !juego->pocion_fuerza_texture) {
        fprintf(stderr, "Aviso: no se pudieron crear los sprites de las pociones (%s)\n", SDL_GetError());
    }

    juego->running = 1;

    return 1;
}

// ---------------------------------------------------------------------------
// Configuración
// ---------------------------------------------------------------------------
// Generador de números aleatorios propio (xorshift32): no toca el rand() global y, con la misma
// semilla, siempre da el mismo mapa
static unsigned int rng_siguiente(unsigned int *estado) {
    unsigned int x = *estado;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *estado = x;
    return x;
}

static int rng_rango(unsigned int *estado, int min, int max) {
    return min + (int)(rng_siguiente(estado) % (unsigned int)(max - min + 1));
}

// Sortea el tipo y las estadísticas de un monstruo. pct_vida y pct_dano escalan sus estadísticas
// según el modo o la oleada, y pct_puntos los puntos que da (100 = normales).
static void sortear_monstruo(Monstruo *m, unsigned int *rng, int pct_vida, int pct_dano, int pct_puntos) {
    int hp, dano;

    if ((int)(rng_siguiente(rng) % 100) < ALEATORIO_PROB_ESQUELETO) {
        // Esqueleto: frágil, pega más fuerte, ve más lejos y ataca desde 2 casillas
        m->tipo = TIPO_ESQUELETO;
        hp = rng_rango(rng, 20, 40);
        dano = rng_rango(rng, 8, 14);
        m->vision_range = rng_rango(rng, 4, 6);
        m->attack_range = 2;
        m->puntos = PUNTOS_ESQUELETO * pct_puntos / 100;
    } else {
        // Slime: aguanta más, pega más suave y ataca cuerpo a cuerpo
        m->tipo = TIPO_SLIME;
        hp = rng_rango(rng, 30, 60);
        dano = rng_rango(rng, 5, 10);
        m->vision_range = rng_rango(rng, 3, 4);
        m->attack_range = 1;
        m->puntos = PUNTOS_SLIME * pct_puntos / 100;
    }

    m->hp = hp * pct_vida / 100;
    if (m->hp < 1) m->hp = 1;
    m->max_hp = m->hp;
    m->attack_damage = dano * pct_dano / 100;
    if (m->attack_damage < 1) m->attack_damage = 1;
}

// Reparte los monstruos por el mapa con tipo y estadísticas al azar (según el modo elegido).
// 'ocupada' trae marcadas las casillas de los héroes; no se modifica (la validación general de
// leer_configuracion marca después las de los monstruos).
static void generar_monstruos_aleatorios(DatosJuego *juego, const int *ocupada) {
    unsigned int *rng = &juego->rng_estado;

    int pct_vida = 100, pct_dano = 100, pct_puntos = 100;
    if (juego->modo >= 0) {
        pct_vida = MODOS[juego->modo].pct_vida;
        pct_dano = MODOS[juego->modo].pct_dano;
        pct_puntos = MODOS[juego->modo].mult_puntos * 100;
    }

    int w = juego->grid_width;
    int h = juego->grid_height;

    // Copia propia para que los monstruos tampoco queden unos sobre otros
    int *usada = (int*)malloc(w * h * sizeof(int));
    if (usada == NULL) {
        fprintf(stderr, "Error al asignar memoria para generar los monstruos\n");
        exit(EXIT_FAILURE);
    }
    memcpy(usada, ocupada, w * h * sizeof(int));

    for (int i = 0; i < juego->monster_count; i++) {
        Monstruo *m = &juego->monstruos[i];
        sortear_monstruo(m, rng, pct_vida, pct_dano, pct_puntos);

        // Casilla libre y lejos de los héroes; si cuesta encontrarla, se pide menos distancia
        int dist_min = m->vision_range + ALEATORIO_DISTANCIA_EXTRA;
        int x = 0, y = 0;
        int encontrada = 0;
        for (int intento = 0; !encontrada; intento++) {
            if (intento > 20000) {
                fprintf(stderr, "No hay casillas libres para colocar el monstruo %d\n", m->id);
                exit(EXIT_FAILURE);
            }
            if (intento > 0 && intento % 100 == 0 && dist_min > 0) dist_min--;

            x = rng_rango(rng, 0, w - 1);
            y = rng_rango(rng, 0, h - 1);
            if (usada[get_grid_index(x, y, w)]) continue;

            encontrada = 1;
            for (int j = 0; j < juego->hero_count; j++) {
                Heroe *hr = &juego->heroes[j];
                if (calcular_distancia_manhattan(x, y, hr->start_coords.x, hr->start_coords.y) < dist_min) {
                    encontrada = 0;
                    break;
                }
            }
        }

        usada[get_grid_index(x, y, w)] = 1;
        m->start_coords.x = x;
        m->start_coords.y = y;
        m->current_x = x;
        m->current_y = y;
    }

    free(usada);
}


void leer_configuracion(const char *nombre_archivo, DatosJuego *juego) {
    FILE *archivo = fopen(nombre_archivo, "r");
    char linea[512];

    if (archivo == NULL) {
        perror("Error al abrir el archivo de configuración");
        exit(EXIT_FAILURE);
    }

    printf("=== Leyendo configuración ===\n");

    juego->hero_count = 0;
    juego->monster_count = 0;
    juego->heroes = NULL;
    juego->monstruos = NULL;
    juego->grid_mutexes = NULL;

    int heroes_capacity = 0;
    int monsters_capacity = 0;

    int aleatorios = 0;            // MONSTER_RANDOM: cuántos monstruos generar al azar
    unsigned int semilla = 0;      // SEED: para repetir el mismo mapa
    int hay_semilla = 0;
    int ancho_grid = 0, alto_grid = 0;
    static unsigned int contador_partidas = 0;

    while (fgets(linea, sizeof(linea), archivo)) {
        if (linea[0] == '\n' || linea[0] == '#') continue;

        if (strstr(linea, "_HP") && strstr(linea, "HERO_")) {
            int hero_num = 0;
            if (sscanf(linea, "HERO_%d_HP", &hero_num) == 1 && hero_num > juego->hero_count) {
                juego->hero_count = hero_num;
            }
        }
        else if (strncmp(linea, "MONSTER_COUNT", 13) == 0) {
            sscanf(linea, "MONSTER_COUNT %d", &juego->monster_count);
        }
        else if (strncmp(linea, "MONSTER_RANDOM", 14) == 0) {
            sscanf(linea, "MONSTER_RANDOM %d", &aleatorios);
        }
        else if (strncmp(linea, "SEED", 4) == 0) {
            if (sscanf(linea, "SEED %u", &semilla) == 1) hay_semilla = 1;
        }
        else if (strncmp(linea, "GRID_SIZE", 9) == 0) {
            sscanf(linea, "GRID_SIZE %d %d", &ancho_grid, &alto_grid);
        }
    }

    // Con un modo elegido en el menú, la cantidad de monstruos la manda el modo y no el archivo
    int infinito = (juego->modo == MODO_INFINITO);
    if (juego->modo >= 0) {
        aleatorios = infinito ? 0 : MODOS[juego->modo].monstruos;
    }

    // Con MONSTER_RANDOM (o con un modo) se ignoran los MONSTER_n_* del archivo: todos los monstruos
    // se generan al azar
    if (aleatorios > 0) {
        if (ancho_grid > 0 && alto_grid > 0) {
            int tope = ancho_grid * alto_grid / ALEATORIO_TOPE_DENSIDAD;
            if (tope < 1) tope = 1;
            if (aleatorios > tope) {
                fprintf(stderr, "Aviso: %d monstruos son demasiados para un mapa de %dx%d; se usan %d\n",
                        aleatorios, ancho_grid, alto_grid, tope);
                aleatorios = tope;
            }
        }
        juego->monster_count = aleatorios;
    }
    // Modo infinito: un grupo fijo de espacios que se reutilizan oleada tras oleada
    if (infinito) {
        juego->monster_count = POOL_INFINITO;
    }
    if ((aleatorios > 0 || infinito) && !hay_semilla) {
        semilla = (unsigned int)time(NULL) * 2654435761u + 97u * (contador_partidas++);
    }
    juego->rng_estado = semilla ? semilla : 1;
    for (int i = 0; i < 4; i++) rng_siguiente(&juego->rng_estado);   // semillas parecidas dan primeros números parecidos

    heroes_capacity = juego->hero_count;

    monsters_capacity = juego->monster_count;

    if (heroes_capacity > 0) {
        juego->heroes = (Heroe*)malloc(heroes_capacity * sizeof(Heroe));
        if (juego->heroes == NULL) {
            fprintf(stderr, "Error al asignar memoria para héroes\n");
            exit(EXIT_FAILURE);
        }
        for (int i = 0; i < heroes_capacity; i++) {
            inicializar_heroe(&juego->heroes[i], i + 1);
        }
    }

    if (monsters_capacity > 0) {
        juego->monstruos = (Monstruo*)malloc(monsters_capacity * sizeof(Monstruo));
        if (juego->monstruos == NULL) {
            fprintf(stderr, "Error al asignar memoria para monstruos\n");
            exit(EXIT_FAILURE);
        }
        for (int i = 0; i < monsters_capacity; i++) {
            inicializar_monstruo(&juego->monstruos[i], i + 1);
        }
    }

    rewind(archivo);

    while (fgets(linea, sizeof(linea), archivo)) {
        if (linea[0] == '\n' || linea[0] == '#') continue;

        if (strncmp(linea, "GRID_SIZE", 9) == 0) {
            sscanf(linea, "GRID_SIZE %d %d", &juego->grid_width, &juego->grid_height);
        }
        else if (strstr(linea, "_HP") && strstr(linea, "HERO_")) {
            int hero_num = 0, hp = 0;
            sscanf(linea, "HERO_%d_HP %d", &hero_num, &hp);
            int idx = hero_num - 1;
            if (idx >= 0 && idx < heroes_capacity) {
                juego->heroes[idx].hp = hp;
                juego->heroes[idx].max_hp = hp;
            }
        }
        else if (strstr(linea, "_ATTACK_DAMAGE") && strstr(linea, "HERO_")) {
            int hero_num = 0, damage = 0;
            sscanf(linea, "HERO_%d_ATTACK_DAMAGE %d", &hero_num, &damage);
            int idx = hero_num - 1;
            if (idx >= 0 && idx < heroes_capacity) {
                juego->heroes[idx].attack_damage = damage;
            }
        }
        else if (strstr(linea, "_ATTACK_RANGE") && strstr(linea, "HERO_")) {
            int hero_num = 0, range = 0;
            sscanf(linea, "HERO_%d_ATTACK_RANGE %d", &hero_num, &range);
            int idx = hero_num - 1;
            if (idx >= 0 && idx < heroes_capacity) {
                juego->heroes[idx].attack_range = range;
            }
        }
        else if (strstr(linea, "_START") && strstr(linea, "HERO_")) {
            int hero_num = 0, x = 0, y = 0;
            sscanf(linea, "HERO_%d_START %d %d", &hero_num, &x, &y);
            int idx = hero_num - 1;
            if (idx >= 0 && idx < heroes_capacity) {
                juego->heroes[idx].start_coords.x = x;
                juego->heroes[idx].start_coords.y = y;
                juego->heroes[idx].current_x = x;
                juego->heroes[idx].current_y = y;
            }
        }
        else if (strstr(linea, "_PATH") && strstr(linea, "HERO_")) {
            int hero_num = 0;
            sscanf(linea, "HERO_%d_PATH", &hero_num);
            int idx = hero_num - 1;
            if (idx >= 0 && idx < heroes_capacity) {
                char *p = strchr(linea, '(');
                while (p != NULL) {
                    int x, y;
                    if (sscanf(p, "(%d,%d)", &x, &y) == 2) {
                        agregar_coordenada_path(&juego->heroes[idx], x, y);
                    }
                    p = strchr(p + 1, '(');
                }

                // El camino puede seguir en las líneas siguientes (las que empiezan con '(')
                while (fgets(linea, sizeof(linea), archivo)) {
                    if (linea[0] != '(') {
                        fseek(archivo, -(long)strlen(linea), SEEK_CUR);
                        break;
                    }
                    p = linea;
                    while (*p) {
                        if (*p == '(') {
                            int x, y;
                            if (sscanf(p, "(%d,%d)", &x, &y) == 2) {
                                agregar_coordenada_path(&juego->heroes[idx], x, y);
                            }
                        }
                        p++;
                    }
                }
            }
        }
        else if (strstr(linea, "_HP") && strstr(linea, "MONSTER_")) {
            int monster_num = 0, hp = 0;
            sscanf(linea, "MONSTER_%d_HP %d", &monster_num, &hp);
            int idx = monster_num - 1;
            if (idx >= 0 && idx < monsters_capacity) {
                juego->monstruos[idx].hp = hp;
                juego->monstruos[idx].max_hp = hp;
            }
        }
        else if (strstr(linea, "_ATTACK_DAMAGE") && strstr(linea, "MONSTER_")) {
            int monster_num = 0, damage = 0;
            sscanf(linea, "MONSTER_%d_ATTACK_DAMAGE %d", &monster_num, &damage);
            int idx = monster_num - 1;
            if (idx >= 0 && idx < monsters_capacity) {
                juego->monstruos[idx].attack_damage = damage;
            }
        }
        else if (strstr(linea, "_VISION_RANGE") && strstr(linea, "MONSTER_")) {
            int monster_num = 0, vision = 0;
            sscanf(linea, "MONSTER_%d_VISION_RANGE %d", &monster_num, &vision);
            int idx = monster_num - 1;
            if (idx >= 0 && idx < monsters_capacity) {
                juego->monstruos[idx].vision_range = vision;
            }
        }
        else if (strstr(linea, "_ATTACK_RANGE") && strstr(linea, "MONSTER_")) {
            int monster_num = 0, range = 0;
            sscanf(linea, "MONSTER_%d_ATTACK_RANGE %d", &monster_num, &range);
            int idx = monster_num - 1;
            if (idx >= 0 && idx < monsters_capacity) {
                juego->monstruos[idx].attack_range = range;
            }
        }

        else if (strstr(linea, "_TIPO") && strstr(linea, "MONSTER_")) {
            int monster_num = 0;
            char nombre[32] = "";
            sscanf(linea, "MONSTER_%d_TIPO %31s", &monster_num, nombre);
            int idx = monster_num - 1;
            if (idx >= 0 && idx < monsters_capacity) {
                if (strcmp(nombre, "SLIME") == 0) {
                    juego->monstruos[idx].tipo = TIPO_SLIME;
                } else if (strcmp(nombre, "ESQUELETO") == 0) {
                    juego->monstruos[idx].tipo = TIPO_ESQUELETO;
                }
            }
        }

        else if (strstr(linea, "_COORDS") && strstr(linea, "MONSTER_")) {
            int monster_num = 0, x = 0, y = 0;
            sscanf(linea, "MONSTER_%d_COORDS %d %d", &monster_num, &x, &y);
            int idx = monster_num - 1;
            if (idx >= 0 && idx < monsters_capacity) {
                juego->monstruos[idx].start_coords.x = x;
                juego->monstruos[idx].start_coords.y = y;
                juego->monstruos[idx].current_x = x;
                juego->monstruos[idx].current_y = y;
            }
        }
    }

    fclose(archivo);

    if (juego->grid_width <= 0 || juego->grid_height <= 0) {
        fprintf(stderr, "Configuración inválida: falta GRID_SIZE o tiene valores no positivos\n");
        exit(EXIT_FAILURE);
    }

    // Modo infinito: todos los espacios parten vacíos; las oleadas los van llenando
    if (infinito) {
        for (int i = 0; i < juego->monster_count; i++) {
            Monstruo *m = &juego->monstruos[i];
            m->is_alive = 0;
            m->estado = MUERTO;
            m->hp = 0;
        }
    }

    int grid_size = juego->grid_width * juego->grid_height;

    // Validar que todas las entidades partan dentro del grid y en casillas distintas
    // (si no, un hilo esperaría para siempre la casilla de otro)
    int *ocupada = (int*)calloc(grid_size, sizeof(int));
    if (ocupada == NULL) {
        fprintf(stderr, "Error al asignar memoria para validar la configuración\n");
        exit(EXIT_FAILURE);
    }
    for (int i = 0; i < juego->hero_count; i++) {
        Heroe *h = &juego->heroes[i];
        if (!coords_validas(h->current_x, h->current_y, juego->grid_width, juego->grid_height)) {
            fprintf(stderr, "Configuración inválida: HEROE %d parte fuera del grid (%d, %d)\n",
                    h->id, h->current_x, h->current_y);
            exit(EXIT_FAILURE);
        }
        int idx = get_grid_index(h->current_x, h->current_y, juego->grid_width);
        if (ocupada[idx]) {
            fprintf(stderr, "Configuración inválida: HEROE %d parte en una casilla ya ocupada (%d, %d)\n",
                    h->id, h->current_x, h->current_y);
            exit(EXIT_FAILURE);
        }
        ocupada[idx] = 1;
    }

    if (aleatorios > 0) {
        generar_monstruos_aleatorios(juego, ocupada);
        printf("Monstruos aleatorios: %d (semilla %u; para repetir este mapa agrega SEED %u al config)\n",
               aleatorios, semilla, semilla);
    }

    // En modo infinito los espacios están vacíos y no hay nada que validar
    for (int i = 0; !infinito && i < juego->monster_count; i++) {
        Monstruo *m = &juego->monstruos[i];
        if (!coords_validas(m->current_x, m->current_y, juego->grid_width, juego->grid_height)) {
            fprintf(stderr, "Configuración inválida: MONSTRUO %d parte fuera del grid (%d, %d)\n",
                    m->id, m->current_x, m->current_y);
            exit(EXIT_FAILURE);
        }
        int idx = get_grid_index(m->current_x, m->current_y, juego->grid_width);
        if (ocupada[idx]) {
            fprintf(stderr, "Configuración inválida: MONSTRUO %d parte en una casilla ya ocupada (%d, %d)\n",
                    m->id, m->current_x, m->current_y);
            exit(EXIT_FAILURE);
        }
        ocupada[idx] = 1;
    }
    free(ocupada);

    juego->grid_mutexes = (pthread_mutex_t*)malloc(grid_size * sizeof(pthread_mutex_t));
    if (juego->grid_mutexes == NULL) {
        fprintf(stderr, "Error al asignar memoria para grid_mutexes\n");
        exit(EXIT_FAILURE);
    }

    for (int i = 0; i < grid_size; i++) {
        pthread_mutex_init(&juego->grid_mutexes[i], NULL);
    }

    printf("=== Configuración cargada ===\n");
    printf("=== Grid mutexes inicializados: %d casillas ===\n\n", grid_size);
}

// ---------------------------------------------------------------------------
// Lógica de monstruos y héroes (un hilo por entidad)
// ---------------------------------------------------------------------------

Heroe* encontrar_heroe_mas_cercano(Monstruo *m, DatosJuego *juego) {
    Heroe *mas_cercano = NULL;
    int distancia_minima = 999999;

    for (int i = 0; i < juego->hero_count; i++) {
        Heroe *h = &juego->heroes[i];
        pthread_mutex_lock(&h->mutex);
        int h_estado = h->estado;
        int h_x = h->current_x;
        int h_y = h->current_y;
        pthread_mutex_unlock(&h->mutex);

        if (h_estado != DEAD) {
            int dist = calcular_distancia_manhattan(m->current_x, m->current_y, h_x, h_y);
            if (dist < distancia_minima) {
                distancia_minima = dist;
                mas_cercano = h;
            }
        }
    }

    return mas_cercano;
}

void alertar_monstruos(Monstruo *alertador, DatosJuego *juego) {
    for (int i = 0; i < juego->monster_count; i++) {
        Monstruo *m = &juego->monstruos[i];
        if (m->id == alertador->id) continue;

        pthread_mutex_lock(&m->mutex);
        if (m->estado == PASIVO) {
            int dist = calcular_distancia_manhattan(
                alertador->current_x, alertador->current_y,
                m->current_x, m->current_y
            );

            if (dist <= alertador->vision_range) {
                m->estado = ALERTA;
                pthread_mutex_unlock(&m->mutex);
                print_safe(&juego->print_mutex, "[MONSTRUO %d] Alertado por MONSTRUO %d\n",
                           m->id, alertador->id);
            } else {
                pthread_mutex_unlock(&m->mutex);
            }
        } else {
            pthread_mutex_unlock(&m->mutex);
        }
    }
}

// Héroe que sigue su camino solo (aliados, o todos los héroes en modo demo)
void* thread_heroe(void *arg) {
    ThreadData *data = (ThreadData*)arg;
    DatosJuego *juego = data->juego;
    Heroe *heroe = &juego->heroes[data->entity_id];
    free(data);

    int tiene_casilla = 0;   // 1 mientras este hilo es dueño del mutex de su casilla actual
    int llego = 0;           // 1 si terminó todo su camino

    int inicial_idx = get_grid_index(heroe->current_x, heroe->current_y, juego->grid_width);
    if (!adquirir_casilla(juego, inicial_idx, &heroe->estado, DEAD)) goto limpiar;
    tiene_casilla = 1;

    print_safe(&juego->print_mutex, "[HEROE %d] Comienza en (%d, %d)\n",
               heroe->id, heroe->current_x, heroe->current_y);

    for (int i = 0; i < heroe->path_length; i++) {
        if (leer_flag(&heroe->estado) == DEAD || leer_flag(&juego->detener)) goto limpiar;

        int nueva_x = heroe->path[i].x;
        int nueva_y = heroe->path[i].y;

        if (!coords_validas(nueva_x, nueva_y, juego->grid_width, juego->grid_height)) {
            continue;
        }

        int viejo_idx = get_grid_index(heroe->current_x, heroe->current_y, juego->grid_width);
        int nuevo_idx = get_grid_index(nueva_x, nueva_y, juego->grid_width);

        if (viejo_idx != nuevo_idx) {
            // Espera la casilla destino; se rinde si el héroe muere o el juego se detiene
            if (!adquirir_casilla(juego, nuevo_idx, &heroe->estado, DEAD)) goto limpiar;

            pthread_mutex_lock(&heroe->mutex);
            heroe->current_x = nueva_x;
            heroe->current_y = nueva_y;
            pthread_mutex_unlock(&heroe->mutex);

            pthread_mutex_unlock(&juego->grid_mutexes[viejo_idx]);
        }

        if (!dormir(juego, MOVEMENT_DELAY)) goto limpiar;

        int hay_monstruos_en_rango;
        do {
            hay_monstruos_en_rango = 0;

            for (int j = 0; j < juego->monster_count; j++) {
                Monstruo *m = &juego->monstruos[j];

                pthread_mutex_lock(&m->mutex);
                if (m->is_alive) {
                    int dist = calcular_distancia_manhattan(
                        heroe->current_x, heroe->current_y,
                        m->current_x, m->current_y
                    );

                    if (dist <= heroe->attack_range) {
                        hay_monstruos_en_rango = 1;

                        int hp_antes = m->hp;
                        m->hp -= heroe->attack_damage;
                        int hp_despues = m->hp > 0 ? m->hp : 0;   // no mostrar HP negativo
                        int murio = 0;
                        int mx = m->current_x;
                        int my = m->current_y;

                        if (m->hp <= 0) {
                            m->hp = 0;
                            m->is_alive = 0;
                            m->estado = MUERTO;
                            murio = 1;
                        }
                        pthread_mutex_unlock(&m->mutex);

                        fx_heroe(heroe, mx, my);
                        print_safe(&juego->print_mutex,
                                   murio ? "[HEROE %d] Ataca a MONSTRUO %d (HP: %d -> %d) ¡MUERTO!\n"
                                         : "[HEROE %d] Ataca a MONSTRUO %d (HP: %d -> %d)\n",
                                   heroe->id, m->id, hp_antes, hp_despues);

                        if (!dormir(juego, ATTACK_DELAY)) goto limpiar;
                        break;
                    }
                }
                pthread_mutex_unlock(&m->mutex);
            }

            // ¿Lo mataron los monstruos?
            pthread_mutex_lock(&heroe->mutex);
            if (heroe->hp <= 0) heroe->estado = DEAD;
            int muerto = (heroe->estado == DEAD);
            pthread_mutex_unlock(&heroe->mutex);

            if (muerto) goto limpiar;

        } while (hay_monstruos_en_rango);
    }

    llego = 1;

limpiar:
    pthread_mutex_lock(&heroe->mutex);
    if (llego && heroe->estado != DEAD) heroe->estado = ARRIVED;
    int murio_heroe = (heroe->estado == DEAD);
    pthread_mutex_unlock(&heroe->mutex);

    if (murio_heroe) {
        print_safe(&juego->print_mutex, "[HEROE %d] Ha muerto\n", heroe->id);
    } else if (llego) {
        print_safe(&juego->print_mutex, "[HEROE %d] Ha llegado a su destino\n", heroe->id);
    }

    if (tiene_casilla) {
        int final_idx = get_grid_index(heroe->current_x, heroe->current_y, juego->grid_width);
        pthread_mutex_unlock(&juego->grid_mutexes[final_idx]);
    }

    return NULL;
}

// Direcciones: 1 arriba, 2 abajo, 3 izquierda, 4 derecha (0 = ninguna)
static void dir_a_delta(int dir, int *dx, int *dy) {
    *dx = 0;
    *dy = 0;
    switch (dir) {
        case 1: *dy = -1; break;
        case 2: *dy = 1; break;
        case 3: *dx = -1; break;
        case 4: *dx = 1; break;
        default: break;
    }
}

// Ataca al monstruo vivo más cercano dentro del rango. Devuelve 1 si atacó a alguno.
static int jugador_atacar(DatosJuego *juego, Heroe *heroe) {
    int mejor = -1;
    int mejor_dist = 1 << 30;

    for (int j = 0; j < juego->monster_count; j++) {
        Monstruo *m = &juego->monstruos[j];
        pthread_mutex_lock(&m->mutex);
        if (m->is_alive) {
            int dist = calcular_distancia_manhattan(
                heroe->current_x, heroe->current_y, m->current_x, m->current_y);
            if (dist <= heroe->attack_range && dist < mejor_dist) {
                mejor = j;
                mejor_dist = dist;
            }
        }
        pthread_mutex_unlock(&m->mutex);
    }

    if (mejor < 0) return 0;

    Monstruo *m = &juego->monstruos[mejor];
    pthread_mutex_lock(&m->mutex);
    if (!m->is_alive) {          // otro héroe lo mató justo ahora
        pthread_mutex_unlock(&m->mutex);
        return 0;
    }
    int hp_antes = m->hp;
    int dano = heroe->attack_damage * (fuerza_activa(heroe) ? FUERZA_MULT : 1);
    m->hp -= dano;
    int hp_despues = m->hp > 0 ? m->hp : 0;
    int murio = 0;
    int mx = m->current_x;
    int my = m->current_y;
    int puntos = m->puntos;
    if (m->hp <= 0) {
        m->hp = 0;
        m->is_alive = 0;
        m->estado = MUERTO;
        murio = 1;
    }
    pthread_mutex_unlock(&m->mutex);

    if (murio) {
        // Los puntos se suman con operaciones atómicas porque los lee el hilo principal (HUD)
        __atomic_add_fetch(&juego->puntaje, puntos, __ATOMIC_RELAXED);
        __atomic_add_fetch(&juego->bajas, 1, __ATOMIC_RELAXED);
    }

    fx_heroe(heroe, mx, my);
    print_safe(&juego->print_mutex,
               murio ? "[HEROE %d] Ataca a MONSTRUO %d (HP: %d -> %d) ¡MUERTO!\n"
                     : "[HEROE %d] Ataca a MONSTRUO %d (HP: %d -> %d)\n",
               heroe->id, m->id, hp_antes, hp_despues);
    return 1;
}

// Intenta dar un paso (dx, dy) sin esperar. Devuelve 1 si se movió.
static int intentar_mover_heroe(DatosJuego *juego, Heroe *heroe, int dx, int dy) {
    int nx = heroe->current_x + dx;
    int ny = heroe->current_y + dy;
    if (!coords_validas(nx, ny, juego->grid_width, juego->grid_height)) return 0;

    int viejo_idx = get_grid_index(heroe->current_x, heroe->current_y, juego->grid_width);
    int nuevo_idx = get_grid_index(nx, ny, juego->grid_width);
    if (viejo_idx == nuevo_idx) return 0;

    if (pthread_mutex_trylock(&juego->grid_mutexes[nuevo_idx]) != 0) return 0;   // casilla ocupada

    pthread_mutex_lock(&heroe->mutex);
    heroe->current_x = nx;
    heroe->current_y = ny;
    pthread_mutex_unlock(&heroe->mutex);

    pthread_mutex_unlock(&juego->grid_mutexes[viejo_idx]);
    return 1;
}

// Héroe controlado por el teclado: cada 0.02 s revisa lo que pide el hilo principal
void* thread_heroe_jugador(void *arg) {
    ThreadData *data = (ThreadData*)arg;
    DatosJuego *juego = data->juego;
    Heroe *heroe = &juego->heroes[data->entity_id];
    free(data);

    int tiene_casilla = 0;
    int cd_mov = 0;     // microsegundos que faltan para poder dar otro paso
    int cd_atq = 0;     // microsegundos que faltan para poder atacar otra vez
    int buf_atq = 0;    // tiempo que le queda a un ataque apretado que aún no se pudo usar
    int buf_mov = 0;    // ídem para un paso
    int dir_buf = 0;    // dirección de ese paso pendiente

    int inicial_idx = get_grid_index(heroe->current_x, heroe->current_y, juego->grid_width);
    if (!adquirir_casilla(juego, inicial_idx, &heroe->estado, DEAD)) goto limpiar;
    tiene_casilla = 1;

    print_safe(&juego->print_mutex, "[HEROE %d] Comienza en (%d, %d) (controlado por el jugador)\n",
               heroe->id, heroe->current_x, heroe->current_y);

    while (!leer_flag(&juego->detener) && leer_flag(&heroe->estado) != DEAD) {
        if (!dormir(juego, TICK_JUGADOR)) break;

        if (cd_mov > 0) cd_mov -= TICK_JUGADOR;
        if (cd_atq > 0) cd_atq -= TICK_JUGADOR;
        if (buf_mov > 0) buf_mov -= TICK_JUGADOR;
        if (buf_atq > 0) buf_atq -= TICK_JUGADOR;

        if (leer_flag(&heroe->estado) == DEAD) break;

        // Teclas apretadas por el hilo principal, aunque ya las hayan soltado (toques rápidos)
        if (__atomic_exchange_n(&heroe->input_tap_atacar, 0, __ATOMIC_ACQ_REL)) {
            buf_atq = INPUT_BUFFER;
        }
        int tap = __atomic_exchange_n(&heroe->input_tap_dir, 0, __ATOMIC_ACQ_REL);
        if (tap != 0) {
            dir_buf = tap;
            buf_mov = INPUT_BUFFER;
        }

        int dx = leer_flag(&heroe->input_dx);
        int dy = leer_flag(&heroe->input_dy);
        int atacar = leer_flag(&heroe->input_atacar);

        // Si no hay ninguna tecla de dirección mantenida, se usa el último toque pendiente
        if (dx == 0 && dy == 0 && buf_mov > 0) {
            dir_a_delta(dir_buf, &dx, &dy);
        }

        // Solo gasta el enfriamiento si de verdad golpeó a alguien
        if ((atacar || buf_atq > 0) && cd_atq <= 0) {
            if (jugador_atacar(juego, heroe)) {
                cd_atq = PLAYER_ATTACK_COOLDOWN;
                buf_atq = 0;
            }
        }

        if ((dx != 0 || dy != 0) && cd_mov <= 0) {
            intentar_mover_heroe(juego, heroe, dx, dy);
            cd_mov = PLAYER_MOVE_COOLDOWN;
            buf_mov = 0;
        }
    }

limpiar:
    pthread_mutex_lock(&heroe->mutex);
    int murio_heroe = (heroe->estado == DEAD);
    pthread_mutex_unlock(&heroe->mutex);

    if (murio_heroe) {
        print_safe(&juego->print_mutex, "[HEROE %d] Ha muerto\n", heroe->id);
    }

    if (tiene_casilla) {
        int final_idx = get_grid_index(heroe->current_x, heroe->current_y, juego->grid_width);
        pthread_mutex_unlock(&juego->grid_mutexes[final_idx]);
    }

    return NULL;
}

// Intenta mover al monstruo a (nx, ny) sin esperar. Devuelve 1 si se movió.
static int intentar_mover_monstruo(DatosJuego *juego, Monstruo *monstruo, int nx, int ny) {
    if (!coords_validas(nx, ny, juego->grid_width, juego->grid_height)) return 0;

    int viejo_idx = get_grid_index(monstruo->current_x, monstruo->current_y, juego->grid_width);
    int nuevo_idx = get_grid_index(nx, ny, juego->grid_width);
    if (viejo_idx == nuevo_idx) return 0;

    if (pthread_mutex_trylock(&juego->grid_mutexes[nuevo_idx]) != 0) return 0;

    pthread_mutex_lock(&monstruo->mutex);
    monstruo->current_x = nx;
    monstruo->current_y = ny;
    pthread_mutex_unlock(&monstruo->mutex);

    pthread_mutex_unlock(&juego->grid_mutexes[viejo_idx]);
    return 1;
}

void* thread_monstruo(void *arg) {
    ThreadData *data = (ThreadData*)arg;
    DatosJuego *juego = data->juego;
    Monstruo *monstruo = &juego->monstruos[data->entity_id];
    free(data);

    int tiene_casilla = 0;

    int inicial_idx = get_grid_index(monstruo->current_x, monstruo->current_y, juego->grid_width);
    if (!adquirir_casilla(juego, inicial_idx, &monstruo->is_alive, 0)) goto limpiar;
    tiene_casilla = 1;

    print_safe(&juego->print_mutex, "[MONSTRUO %d] Comienza en (%d, %d)\n",
               monstruo->id, monstruo->current_x, monstruo->current_y);

    while (!leer_flag(&juego->detener)) {
        pthread_mutex_lock(&monstruo->mutex);
        int vivo = monstruo->is_alive;
        int estado = monstruo->estado;
        pthread_mutex_unlock(&monstruo->mutex);

        if (!vivo) break;

        if (estado == PASIVO) {
            int heroe_detectado = 0;
            for (int i = 0; i < juego->hero_count; i++) {
                Heroe *h = &juego->heroes[i];

                pthread_mutex_lock(&h->mutex);
                int h_estado = h->estado;
                int h_x = h->current_x;
                int h_y = h->current_y;
                pthread_mutex_unlock(&h->mutex);

                if (h_estado != DEAD) {
                    int dist = calcular_distancia_manhattan(
                        monstruo->current_x, monstruo->current_y, h_x, h_y
                    );

                    if (dist <= monstruo->vision_range) {
                        pthread_mutex_lock(&monstruo->mutex);
                        monstruo->estado = ALERTA;
                        pthread_mutex_unlock(&monstruo->mutex);

                        print_safe(&juego->print_mutex, "[MONSTRUO %d] ¡Detecta a HEROE %d!\n",
                                   monstruo->id, h->id);

                        alertar_monstruos(monstruo, juego);
                        heroe_detectado = 1;
                        break;
                    }
                }
            }

            if (!heroe_detectado) {
                if (!dormir(juego, MOVEMENT_DELAY)) break;
            }
        }
        else if (estado == ALERTA) {
            Heroe *objetivo = encontrar_heroe_mas_cercano(monstruo, juego);

            if (objetivo == NULL) {
                break;   // no quedan héroes vivos
            }

            pthread_mutex_lock(&objetivo->mutex);
            int obj_x = objetivo->current_x;
            int obj_y = objetivo->current_y;
            pthread_mutex_unlock(&objetivo->mutex);

            int dist = calcular_distancia_manhattan(
                monstruo->current_x, monstruo->current_y, obj_x, obj_y
            );

            if (dist <= monstruo->attack_range) {
                pthread_mutex_lock(&objetivo->mutex);
                int hp_antes = objetivo->hp;
                objetivo->hp -= monstruo->attack_damage;
                int hp_despues = objetivo->hp > 0 ? objetivo->hp : 0;   // no mostrar HP negativo
                int derrotado = 0;

                if (objetivo->hp <= 0) {
                    objetivo->hp = 0;
                    objetivo->estado = DEAD;
                    derrotado = 1;
                }
                pthread_mutex_unlock(&objetivo->mutex);

                fx_monstruo(monstruo, obj_x, obj_y);
                print_safe(&juego->print_mutex,
                           derrotado ? "[MONSTRUO %d] Ataca a HEROE %d (HP: %d -> %d) ¡DERROTADO!\n"
                                     : "[MONSTRUO %d] Ataca a HEROE %d (HP: %d -> %d)\n",
                           monstruo->id, objetivo->id, hp_antes, hp_despues);

                if (!dormir(juego, ATTACK_DELAY)) break;
            }
            else {
                int old_x = monstruo->current_x;
                int old_y = monstruo->current_y;

                // Paso principal: acercarse en X; si ya está alineado en X, en Y.
                // Paso alternativo: acercarse en Y (si hace falta), por si la casilla principal está ocupada.
                int dx = (obj_x > old_x) - (obj_x < old_x);
                int dy = (obj_y > old_y) - (obj_y < old_y);

                int movido = 0;
                if (dx != 0) {
                    movido = intentar_mover_monstruo(juego, monstruo, old_x + dx, old_y);
                    if (!movido && dy != 0) {
                        movido = intentar_mover_monstruo(juego, monstruo, old_x, old_y + dy);
                    }
                } else if (dy != 0) {
                    movido = intentar_mover_monstruo(juego, monstruo, old_x, old_y + dy);
                }
                (void)movido;   // si no pudo moverse, simplemente reintenta en el próximo ciclo

                if (!dormir(juego, MOVEMENT_DELAY)) break;
            }
        } else {
            // MUERTO u otro estado: no hay nada que hacer
            if (!dormir(juego, LOCK_RETRY_DELAY)) break;
        }
    }

limpiar:
    if (tiene_casilla) {
        int final_idx = get_grid_index(monstruo->current_x, monstruo->current_y, juego->grid_width);
        pthread_mutex_unlock(&juego->grid_mutexes[final_idx]);
    }

    // Lo último que hace el hilo: avisar que terminó (así el hilo principal puede unirlo sin esperar)
    escribir_flag(&monstruo->terminado, 1);
    return NULL;
}

// ---------------------------------------------------------------------------
// Inventario (solo lo toca el hilo principal)
// ---------------------------------------------------------------------------

static void poner_aviso(DatosJuego *juego, const char *texto) {
    snprintf(juego->aviso, sizeof(juego->aviso), "%s", texto);
    juego->aviso_hasta = SDL_GetTicks() + AVISO_MS;
}

// Vacía el inventario al empezar una partida. El modo fácil (tutorial) parte con una poción de vida.
static void inventario_iniciar(DatosJuego *juego) {
    for (int i = 0; i < INV_RANURAS; i++) juego->inventario[i] = ITEM_NINGUNO;
    juego->aviso[0] = '\0';
    juego->aviso_hasta = 0;

    if (juego->modo == MODO_FACIL && !juego->modo_demo) {
        juego->inventario[0] = ITEM_POCION_VIDA;
        poner_aviso(juego, "TIENES UNA POCION DE VIDA: USA LA TECLA Q");
    }
}

// Guarda un objeto en la primera ranura libre. Devuelve 0 si el inventario está lleno.
static int dar_objeto(DatosJuego *juego, int item) {
    char texto[64];
    for (int i = 0; i < INV_RANURAS; i++) {
        if (juego->inventario[i] == ITEM_NINGUNO) {
            juego->inventario[i] = item;
            snprintf(texto, sizeof(texto), "OBTIENES %s: TECLA %c", ITEMS[item].nombre, TECLAS_INVENTARIO[i]);
            poner_aviso(juego, texto);
            print_safe(&juego->print_mutex, "[INVENTARIO] %s en la ranura %d (tecla %c)\n",
                       ITEMS[item].nombre, i + 1, TECLAS_INVENTARIO[i]);
            return 1;
        }
    }
    poner_aviso(juego, "INVENTARIO LLENO: USA ALGUN OBJETO");
    print_safe(&juego->print_mutex, "[INVENTARIO] Lleno: se pierde %s\n", ITEMS[item].nombre);
    return 0;
}

// Premio al terminar una oleada: un objeto al azar
static void dar_premio(DatosJuego *juego) {
    int item = ((int)(rng_siguiente(&juego->rng_estado) % 100) < PROB_POCION_VIDA)
                   ? ITEM_POCION_VIDA : ITEM_POCION_FUERZA;
    dar_objeto(juego, item);
}

// Usa el objeto de una ranura (0 = Q, 1 = W, 2 = E, 3 = R). Si no se pudo usar, no se gasta.
static void usar_objeto(DatosJuego *juego, int ranura) {
    if (juego->modo_demo || juego->hero_count == 0) return;
    if (ranura < 0 || ranura >= INV_RANURAS) return;

    int item = juego->inventario[ranura];
    if (item == ITEM_NINGUNO) return;

    Heroe *h = &juego->heroes[0];
    char texto[64];

    if (item == ITEM_POCION_VIDA) {
        pthread_mutex_lock(&h->mutex);
        int vivo = (h->estado != DEAD);
        int lleno = (h->hp >= h->max_hp);
        int hp_antes = h->hp;
        if (vivo && !lleno) {
            h->hp += POCION_VIDA_CURA;
            if (h->hp > h->max_hp) h->hp = h->max_hp;
        }
        int curado = h->hp - hp_antes;
        pthread_mutex_unlock(&h->mutex);

        if (!vivo) return;
        if (lleno) {
            poner_aviso(juego, "VIDA COMPLETA: NO SE GASTA LA POCION");
            return;
        }
        snprintf(texto, sizeof(texto), "POCION DE VIDA: +%d", curado);
    } else if (item == ITEM_POCION_FUERZA) {
        // Si ya estaba activa, la duración se renueva (no se suma)
        __atomic_store_n(&h->fuerza_hasta, SDL_GetTicks() + FUERZA_DURACION_MS, __ATOMIC_RELEASE);
        snprintf(texto, sizeof(texto), "FUERZA X%d POR %d SEGUNDOS", FUERZA_MULT, FUERZA_DURACION_MS / 1000);
    } else {
        return;
    }

    juego->inventario[ranura] = ITEM_NINGUNO;
    poner_aviso(juego, texto);
    print_safe(&juego->print_mutex, "[INVENTARIO] Usas %s (tecla %c)\n",
               ITEMS[item].nombre, TECLAS_INVENTARIO[ranura]);
}

// Teclas Q, W, E, R -> ranura 0..3 (-1 si no es ninguna)
static int ranura_de_scancode(SDL_Scancode sc) {
    switch (sc) {
        case SDL_SCANCODE_Q: return 0;
        case SDL_SCANCODE_W: return 1;
        case SDL_SCANCODE_E: return 2;
        case SDL_SCANCODE_R: return 3;
        default: return -1;
    }
}

// ---------------------------------------------------------------------------
// Modo infinito: oleadas
// ---------------------------------------------------------------------------

// Hace aparecer un monstruo nuevo en el espacio m: lejos del héroe, en una casilla libre y ya en
// alerta (viene a por el jugador). Devuelve 0 si no encontró dónde ponerlo (se reintenta después).
static int aparecer_monstruo(DatosJuego *juego, Monstruo *m) {
    if (juego->hero_count == 0) return 0;

    Heroe *jugador = &juego->heroes[0];
    pthread_mutex_lock(&jugador->mutex);
    int jx = jugador->current_x;
    int jy = jugador->current_y;
    pthread_mutex_unlock(&jugador->mutex);

    unsigned int *rng = &juego->rng_estado;
    int w = juego->grid_width;
    int h = juego->grid_height;

    int dist_min = OLEADA_DISTANCIA;
    int x = 0, y = 0;
    int encontrada = 0;
    for (int intento = 0; intento < 300 && !encontrada; intento++) {
        if (intento > 0 && intento % 60 == 0 && dist_min > 2) dist_min--;
        x = rng_rango(rng, 0, w - 1);
        y = rng_rango(rng, 0, h - 1);
        if (calcular_distancia_manhattan(x, y, jx, jy) < dist_min) continue;

        // Si el mutex de la casilla está libre, nadie está ahí
        int idx = get_grid_index(x, y, w);
        if (pthread_mutex_trylock(&juego->grid_mutexes[idx]) != 0) continue;
        pthread_mutex_unlock(&juego->grid_mutexes[idx]);
        encontrada = 1;
    }
    if (!encontrada) return 0;

    // Cada oleada trae monstruos un poco más fuertes, y que dan más puntos
    int n = juego->oleada - 1;
    int pct_vida = MODOS[MODO_INFINITO].pct_vida + 8 * n;
    int pct_dano = MODOS[MODO_INFINITO].pct_dano + 5 * n;
    int pct_puntos = MODOS[MODO_INFINITO].mult_puntos * (100 + 10 * n);

    pthread_mutex_lock(&m->mutex);
    sortear_monstruo(m, rng, pct_vida, pct_dano, pct_puntos);
    m->current_x = x;
    m->current_y = y;
    m->start_coords.x = x;
    m->start_coords.y = y;
    m->is_alive = 1;
    m->estado = ALERTA;
    m->fx_frames = 0;
    pthread_mutex_unlock(&m->mutex);
    escribir_flag(&m->terminado, 0);

    ThreadData *data = (ThreadData*)malloc(sizeof(ThreadData));
    data->juego = juego;
    data->entity_id = (int)(m - juego->monstruos);
    if (pthread_create(&m->thread, NULL, thread_monstruo, data) != 0) {
        fprintf(stderr, "Error al crear el hilo del MONSTRUO %d\n", m->id);
        free(data);
        pthread_mutex_lock(&m->mutex);
        m->is_alive = 0;
        m->estado = MUERTO;
        pthread_mutex_unlock(&m->mutex);
        return 0;
    }
    m->hilo_activo = 1;
    return 1;
}

// Se llama desde el hilo principal en cada cuadro del modo infinito:
// recoge los hilos que ya terminaron, abre una oleada nueva cuando no queda nadie y
// hace aparecer los monstruos pendientes.
static void actualizar_oleadas(DatosJuego *juego) {
    for (int i = 0; i < juego->monster_count; i++) {
        Monstruo *m = &juego->monstruos[i];
        if (m->hilo_activo && leer_flag(&m->terminado)) {
            pthread_join(m->thread, NULL);
            m->hilo_activo = 0;
        }
    }

    if (juego->por_aparecer == 0 && contar_monstruos_vivos(juego) == 0) {
        juego->oleada++;
        int n = OLEADA_BASE + OLEADA_CRECE * (juego->oleada - 1);
        if (n > OLEADA_MAX) n = OLEADA_MAX;
        int tope = juego->grid_width * juego->grid_height / ALEATORIO_TOPE_DENSIDAD;   // que quepan en el mapa
        if (tope < 1) tope = 1;
        if (n > tope) n = tope;
        juego->por_aparecer = n;

        if (juego->oleada > 1 && juego->hero_count > 0) {
            Heroe *jugador = &juego->heroes[0];
            pthread_mutex_lock(&jugador->mutex);
            if (jugador->estado != DEAD) {
                jugador->hp += OLEADA_CURA;
                if (jugador->hp > jugador->max_hp) jugador->hp = jugador->max_hp;
            }
            pthread_mutex_unlock(&jugador->mutex);
        }
        print_safe(&juego->print_mutex, "\n=== OLEADA %d: %d monstruos ===\n", juego->oleada, n);
        if (juego->oleada > 1) dar_premio(juego);   // la oleada anterior quedó superada
    }

    // Solo se usan espacios libres: sin hilo pendiente de unir y sin monstruo vivo
    for (int i = 0; i < juego->monster_count && juego->por_aparecer > 0; i++) {
        Monstruo *m = &juego->monstruos[i];
        if (m->hilo_activo) continue;
        if (aparecer_monstruo(juego, m)) {
            juego->por_aparecer--;
        } else {
            break;   // no hubo dónde ponerlo; se reintenta en el próximo cuadro
        }
    }
}

// ---------------------------------------------------------------------------
// Fin de partida, hilos y limpieza
// ---------------------------------------------------------------------------

// Devuelve EN_CURSO mientras la partida siga, o el resultado final.
int evaluar_fin(DatosJuego *juego) {
    int monstruos_vivos = 0;
    int monstruos_en_alerta = 0;
    int heroes_vivos = 0;
    int heroes_en_camino = 0;

    for (int i = 0; i < juego->monster_count; i++) {
        Monstruo *m = &juego->monstruos[i];
        pthread_mutex_lock(&m->mutex);
        if (m->is_alive) {
            monstruos_vivos++;
            if (m->estado == ALERTA) monstruos_en_alerta++;
        }
        pthread_mutex_unlock(&m->mutex);
    }

    for (int i = 0; i < juego->hero_count; i++) {
        Heroe *h = &juego->heroes[i];
        pthread_mutex_lock(&h->mutex);
        if (h->estado != DEAD) {
            heroes_vivos++;
            if (h->estado == MOVING || h->estado == FIGHTING) heroes_en_camino++;
        }
        pthread_mutex_unlock(&h->mutex);
    }

    // Con héroe controlado: se pierde si muere el héroe 1, se gana si caen todos los monstruos
    if (!juego->modo_demo && juego->hero_count > 0) {
        Heroe *jugador = &juego->heroes[0];
        pthread_mutex_lock(&jugador->mutex);
        int jugador_vivo = (jugador->estado != DEAD);
        pthread_mutex_unlock(&jugador->mutex);

        if (!jugador_vivo) return DERROTA;
        if (juego->modo == MODO_INFINITO) return EN_CURSO;   // el modo infinito no se gana, se sobrevive
        if (monstruos_vivos == 0) return VICTORIA;
        return EN_CURSO;
    }

    // Modo demo
    if (heroes_vivos == 0) return DERROTA;
    if (monstruos_vivos == 0) return VICTORIA;
    // Todos los héroes terminaron su camino y ningún monstruo los está persiguiendo
    if (heroes_en_camino == 0 && monstruos_en_alerta == 0) return HEROES_LLEGARON;

    return EN_CURSO;
}

void unir_threads(DatosJuego *juego) {
    for (int i = 0; i < juego->heroes_creados; i++) {
        pthread_join(juego->heroes[i].thread, NULL);
    }
    // En el modo infinito los hilos de monstruos se crean a lo largo de la partida:
    // se une cada uno que siga activo, esté en el espacio que esté
    for (int i = 0; i < juego->monster_count; i++) {
        if (juego->monstruos[i].hilo_activo) {
            pthread_join(juego->monstruos[i].thread, NULL);
            juego->monstruos[i].hilo_activo = 0;
        }
    }
    juego->heroes_creados = 0;
    juego->monstruos_creados = 0;
}

// Crea un hilo por héroe y por monstruo. El héroe 1 lo controla el jugador salvo en modo demo.
// Devuelve 0 si falló (ya detuvo y esperó a los hilos que alcanzó a crear).
int crear_threads(DatosJuego *juego) {
    for (int i = 0; i < juego->hero_count; i++) {
        ThreadData *data = (ThreadData*)malloc(sizeof(ThreadData));
        data->juego = juego;
        data->entity_id = i;
        void *(*rutina)(void*) = (i == 0 && !juego->modo_demo) ? thread_heroe_jugador : thread_heroe;
        if (pthread_create(&juego->heroes[i].thread, NULL, rutina, data) != 0) {
            fprintf(stderr, "Error al crear el hilo del HEROE %d\n", i + 1);
            free(data);
            escribir_flag(&juego->detener, 1);
            unir_threads(juego);
            return 0;
        }
        juego->heroes_creados++;
    }

    for (int i = 0; i < juego->monster_count; i++) {
        if (!juego->monstruos[i].is_alive) continue;   // espacio vacío (modo infinito): lo llenará una oleada
        ThreadData *data = (ThreadData*)malloc(sizeof(ThreadData));
        data->juego = juego;
        data->entity_id = i;
        if (pthread_create(&juego->monstruos[i].thread, NULL, thread_monstruo, data) != 0) {
            fprintf(stderr, "Error al crear el hilo del MONSTRUO %d\n", i + 1);
            free(data);
            escribir_flag(&juego->detener, 1);
            unir_threads(juego);
            return 0;
        }
        juego->monstruos[i].hilo_activo = 1;
        juego->monstruos_creados++;
    }

    return 1;
}

void liberar_heroe(Heroe *h) {
    if (h->path != NULL) {
        free(h->path);
        h->path = NULL;
    }
    pthread_mutex_destroy(&h->mutex);
}

void liberar_monstruo(Monstruo *m) {
    pthread_mutex_destroy(&m->mutex);
}

// Libera lo que crea leer_configuracion (héroes, monstruos y mutexes del grid)
void liberar_entidades(DatosJuego *juego) {
    if (juego->heroes != NULL) {
        for (int i = 0; i < juego->hero_count; i++) {
            liberar_heroe(&juego->heroes[i]);
        }
        free(juego->heroes);
        juego->heroes = NULL;
    }

    if (juego->monstruos != NULL) {
        for (int i = 0; i < juego->monster_count; i++) {
            liberar_monstruo(&juego->monstruos[i]);
        }
        free(juego->monstruos);
        juego->monstruos = NULL;
    }

    if (juego->grid_mutexes != NULL) {
        int grid_size = juego->grid_width * juego->grid_height;
        for (int i = 0; i < grid_size; i++) {
            pthread_mutex_destroy(&juego->grid_mutexes[i]);
        }
        free(juego->grid_mutexes);
        juego->grid_mutexes = NULL;
    }
}

void liberar_juego(DatosJuego *juego) {
    liberar_entidades(juego);

    pthread_mutex_destroy(&juego->print_mutex);
    pthread_mutex_destroy(&juego->render_mutex);

    // Liberar texturas ANTES de destruir el renderer
    if (juego->heroe_texture) {
        SDL_DestroyTexture(juego->heroe_texture);
        juego->heroe_texture = NULL;
    }

    if (juego->slime_texture) {
        SDL_DestroyTexture(juego->slime_texture);
        juego->slime_texture = NULL;
    }

    if (juego->esqueleto_texture) {
        SDL_DestroyTexture(juego->esqueleto_texture);
        juego->esqueleto_texture = NULL;
    }

    if (juego->pocion_vida_texture) {
        SDL_DestroyTexture(juego->pocion_vida_texture);
        juego->pocion_vida_texture = NULL;
    }

    if (juego->pocion_fuerza_texture) {
        SDL_DestroyTexture(juego->pocion_fuerza_texture);
        juego->pocion_fuerza_texture = NULL;
    }

    if (juego->renderer) {
        SDL_DestroyRenderer(juego->renderer);
        juego->renderer = NULL;
    }

    if (juego->window) {
        SDL_DestroyWindow(juego->window);
        juego->window = NULL;
    }

    // Cerrar SDL_image antes de SDL_Quit
    IMG_Quit();
    SDL_Quit();
}

// ---------------------------------------------------------------------------
// Teclado
// ---------------------------------------------------------------------------

// Direcciones: 1 arriba, 2 abajo, 3 izquierda, 4 derecha (0 = ninguna).
// Solo las flechas: Q, W, E y R son del inventario.
static int dir_de_scancode(SDL_Scancode sc) {
    switch (sc) {
        case SDL_SCANCODE_UP:    return 1;
        case SDL_SCANCODE_DOWN:  return 2;
        case SDL_SCANCODE_LEFT:  return 3;
        case SDL_SCANCODE_RIGHT: return 4;
        default: return 0;
    }
}

static int dir_presionada(const Uint8 *k, int dir) {
    switch (dir) {
        case 1: return k[SDL_SCANCODE_UP];
        case 2: return k[SDL_SCANCODE_DOWN];
        case 3: return k[SDL_SCANCODE_LEFT];
        case 4: return k[SDL_SCANCODE_RIGHT];
        default: return 0;
    }
}

// Traduce las teclas apretadas a lo que pide el héroe 1. Si hay varias direcciones apretadas
// manda la última que se apretó, y si se suelta se usa otra que siga apretada.
static void actualizar_input_jugador(DatosJuego *juego, int *ultima_dir) {
    if (juego->modo_demo || juego->hero_count == 0) return;

    const Uint8 *k = SDL_GetKeyboardState(NULL);

    if (*ultima_dir == 0 || !dir_presionada(k, *ultima_dir)) {
        *ultima_dir = 0;
        for (int d = 1; d <= 4; d++) {
            if (dir_presionada(k, d)) {
                *ultima_dir = d;
                break;
            }
        }
    }

    int dx, dy;
    dir_a_delta(*ultima_dir, &dx, &dy);

    Heroe *h = &juego->heroes[0];
    escribir_flag(&h->input_dx, dx);
    escribir_flag(&h->input_dy, dy);
    escribir_flag(&h->input_atacar, k[SDL_SCANCODE_SPACE] ? 1 : 0);
}

// Vuelve a cargar héroes, monstruos y mapa desde el archivo (aún sin hilos)
static void reiniciar_entidades(DatosJuego *juego, const char *archivo_config) {
    liberar_entidades(juego);
    juego->resultado = EN_CURSO;
    juego->detener = 0;
    leer_configuracion(archivo_config, juego);
}

// Récords: un archivo de texto con un número por modo (fácil, medio, difícil, infinito)
static void cargar_records(DatosJuego *juego) {
    FILE *f = fopen(ARCHIVO_RECORDS, "r");
    if (f == NULL) return;   // todavía no hay récords guardados
    for (int i = 0; i < NUM_MODOS; i++) {
        int v;
        if (fscanf(f, "%d", &v) != 1) break;
        if (v > 0) juego->records[i] = v;
    }
    fclose(f);
}

static void guardar_records(const DatosJuego *juego) {
    FILE *f = fopen(ARCHIVO_RECORDS, "w");
    if (f == NULL) {
        fprintf(stderr, "No se pudo guardar %s\n", ARCHIVO_RECORDS);
        return;
    }
    for (int i = 0; i < NUM_MODOS; i++) fprintf(f, "%d\n", juego->records[i]);
    fclose(f);
}

// Se llama una vez al terminar la partida (los hilos ya están detenidos):
// calcula el bonus por vida restante y actualiza el récord del modo.
static void cerrar_puntaje(DatosJuego *juego) {
    juego->bonus = 0;
    juego->nuevo_record = 0;
    if (juego->modo_demo || juego->modo < 0 || juego->hero_count == 0) return;

    if (juego->resultado == VICTORIA) {
        juego->bonus = juego->heroes[0].hp * BONUS_POR_VIDA * MODOS[juego->modo].mult_puntos;
    }

    int total = juego->puntaje + juego->bonus;
    if (total > juego->records[juego->modo]) {
        juego->records[juego->modo] = total;
        juego->nuevo_record = 1;
        guardar_records(juego);
    }
    print_safe(&juego->print_mutex, "Puntaje: %d + bonus %d = %d (récord: %d)\n",
               juego->puntaje, juego->bonus, total, juego->records[juego->modo]);
}

// Pasa a la pantalla de juego y lanza los hilos. Devuelve 0 si falló.
static int comenzar_partida(DatosJuego *juego) {
    juego->puntaje = 0;
    juego->bajas = 0;
    juego->bonus = 0;
    juego->nuevo_record = 0;
    juego->oleada = 0;
    juego->por_aparecer = 0;
    inventario_iniciar(juego);

    printf("=== INICIANDO SIMULACIÓN ===\n");
    if (juego->modo >= 0) printf("Modo: %s\n", MODOS[juego->modo].nombre);
    printf("Grid: %dx%d\n", juego->grid_width, juego->grid_height);
    printf("Héroes: %d (Azul)\n", juego->hero_count);
    printf("Monstruos: %d (Rojo)\n\n", juego->monster_count);

    if (!crear_threads(juego)) return 0;

    juego->ticks_inicio = SDL_GetTicks();
    juego->pantalla = PANTALLA_JUEGO;
    if (juego->modo >= 0) {
        char titulo[96];
        snprintf(titulo, sizeof(titulo), "Script-Fury - %s", MODOS[juego->modo].nombre);
        SDL_SetWindowTitle(juego->window, titulo);
    } else {
        SDL_SetWindowTitle(juego->window, "Script-Fury");
    }
    return 1;
}

int main(int argc, char *argv[]) {
    const char *archivo_config = NULL;
    int auto_cerrar = 0;   // --auto: salta el menú y cierra sola 2 s después de terminar la partida
    int modo_demo = 0;     // --demo: los héroes siguen su camino solos, sin jugador
    int modo_inicial = MODO_CONFIG;   // --modo N: con --auto, juega directo en ese modo (0 a 3)

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--auto") == 0) {
            auto_cerrar = 1;
        } else if (strcmp(argv[i], "--modo") == 0 && i + 1 < argc) {
            modo_inicial = atoi(argv[++i]);
            if (modo_inicial < 0 || modo_inicial >= NUM_MODOS) modo_inicial = MODO_CONFIG;
        } else if (strcmp(argv[i], "--demo") == 0) {
            modo_demo = 1;
        } else if (archivo_config == NULL && argv[i][0] != '-') {
            archivo_config = argv[i];
        } else {
            archivo_config = NULL;
            break;
        }
    }

    if (archivo_config == NULL) {
        fprintf(stderr, "Uso: %s <archivo_configuracion> [--demo] [--auto] [--modo 0-3]\n", argv[0]);
        fprintf(stderr, "  --demo  los héroes siguen su camino solos (sin controlar a ninguno)\n");
        fprintf(stderr, "  --modo  0 fácil, 1 medio, 2 difícil, 3 infinito (con --auto; sin esto se usan los monstruos del archivo)\n");
        fprintf(stderr, "  --auto  salta el menú y cierra la ventana sola 2 s después de terminar la partida\n");
        return EXIT_FAILURE;
    }

    DatosJuego juego;
    memset(&juego, 0, sizeof(juego));
    juego.modo_demo = modo_demo;
    juego.modo = modo_demo ? MODO_CONFIG : modo_inicial;   // (memset deja 0 = FACIL, por eso se pone aquí)
    juego.rng_estado = 1;
    pthread_mutex_init(&juego.print_mutex, NULL);
    pthread_mutex_init(&juego.render_mutex, NULL);

    leer_configuracion(archivo_config, &juego);

    if (!inicializar_sdl(&juego)) {
        fprintf(stderr, "Error al inicializar SDL2\n");
        liberar_juego(&juego);
        return EXIT_FAILURE;
    }

    cargar_records(&juego);

    // Se parte en el menú; con --auto se salta directo a la partida
    juego.pantalla = PANTALLA_MENU;
    if (auto_cerrar && !comenzar_partida(&juego)) {
        liberar_juego(&juego);
        return EXIT_FAILURE;
    }

    // Loop principal SDL
    SDL_Event event;
    Uint32 tick_fin = 0;
    int ultima_dir = 0;
    while (juego.running) {
        int iniciar = 0;       // JUGAR en el menú (abre la pantalla de modos)
        int elegir_modo = 0;   // ENTER o clic sobre un modo
        int reiniciar = 0;     // R al terminar la partida
        int volver_menu = 0;   // M al terminar la partida

        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) {
                juego.running = 0;
            }

            if (juego.pantalla == PANTALLA_MENU) {
                if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT) {
                    SDL_Rect boton = rect_boton_jugar();
                    if (punto_en_rect(&boton, event.button.x, event.button.y)) iniciar = 1;
                }
                if (event.type == SDL_KEYDOWN && !event.key.repeat) {
                    SDL_Keycode k = event.key.keysym.sym;
                    if (k == SDLK_ESCAPE) {
                        juego.running = 0;
                    } else if (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE) {
                        iniciar = 1;
                    }
                }
                continue;
            }

            if (juego.pantalla == PANTALLA_MODOS) {
                if (event.type == SDL_MOUSEMOTION) {
                    for (int i = 0; i < NUM_MODOS; i++) {
                        SDL_Rect caja = rect_modo(i);
                        if (punto_en_rect(&caja, event.motion.x, event.motion.y)) juego.seleccion_modo = i;
                    }
                }
                if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT) {
                    for (int i = 0; i < NUM_MODOS; i++) {
                        SDL_Rect caja = rect_modo(i);
                        if (punto_en_rect(&caja, event.button.x, event.button.y)) {
                            juego.seleccion_modo = i;
                            elegir_modo = 1;
                        }
                    }
                }
                if (event.type == SDL_KEYDOWN && !event.key.repeat) {
                    SDL_Keycode k = event.key.keysym.sym;
                    if (k == SDLK_ESCAPE) {
                        juego.pantalla = PANTALLA_MENU;
                    } else if (k == SDLK_UP || k == SDLK_w) {
                        juego.seleccion_modo = (juego.seleccion_modo + NUM_MODOS - 1) % NUM_MODOS;
                    } else if (k == SDLK_DOWN || k == SDLK_s) {
                        juego.seleccion_modo = (juego.seleccion_modo + 1) % NUM_MODOS;
                    } else if (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE) {
                        elegir_modo = 1;
                    }
                }
                continue;
            }

            if (event.type == SDL_KEYDOWN && !event.key.repeat) {
                SDL_Scancode sc = event.key.keysym.scancode;
                if (event.key.keysym.sym == SDLK_ESCAPE) {
                    juego.running = 0;
                } else if (sc == SDL_SCANCODE_R && juego.resultado != EN_CURSO) {
                    reiniciar = 1;
                } else if (sc == SDL_SCANCODE_M && juego.resultado != EN_CURSO) {
                    volver_menu = 1;
                } else if (!juego.modo_demo && juego.hero_count > 0) {
                    // Se avisa al héroe en cuanto se aprieta la tecla (no solo cuando se revisa el
                    // estado del teclado), para que un toque muy corto no se pierda
                    Heroe *jugador = &juego.heroes[0];
                    if (sc == SDL_SCANCODE_SPACE) {
                        escribir_flag(&jugador->input_tap_atacar, 1);
                    } else if (ranura_de_scancode(sc) >= 0) {
                        if (juego.resultado == EN_CURSO) usar_objeto(&juego, ranura_de_scancode(sc));
                    } else if (dir_de_scancode(sc) != 0) {
                        ultima_dir = dir_de_scancode(sc);
                        escribir_flag(&jugador->input_tap_dir, ultima_dir);
                    }
                }
            }
        }

        if (iniciar && juego.running) {
            juego.pantalla = PANTALLA_MODOS;
        }

        if (elegir_modo && juego.running) {
            // Se recarga el mapa con el modo elegido (cantidad de monstruos y fuerza)
            juego.modo = juego.seleccion_modo;
            reiniciar_entidades(&juego, archivo_config);
            ultima_dir = 0;
            if (!comenzar_partida(&juego)) {
                liberar_juego(&juego);
                return EXIT_FAILURE;
            }
        }

        if (reiniciar && juego.running) {
            // Los hilos ya terminaron al acabar la partida: se vuelve a cargar todo desde el archivo
            reiniciar_entidades(&juego, archivo_config);
            ultima_dir = 0;
            if (!comenzar_partida(&juego)) {
                liberar_juego(&juego);
                return EXIT_FAILURE;
            }
        }

        if (volver_menu && juego.running) {
            reiniciar_entidades(&juego, archivo_config);
            juego.pantalla = PANTALLA_MENU;
            SDL_SetWindowTitle(juego.window, "Script-Fury");
        }

        if (juego.pantalla == PANTALLA_JUEGO && juego.resultado == EN_CURSO) {
            actualizar_input_jugador(&juego, &ultima_dir);
            if (juego.modo == MODO_INFINITO) actualizar_oleadas(&juego);

            int resultado = evaluar_fin(&juego);
            if (resultado != EN_CURSO) {
                const char *mensaje;
                const char *titulo;
                if (resultado == VICTORIA) {
                    mensaje = "VICTORIA: todos los monstruos fueron derrotados";
                    titulo = "Script-Fury - VICTORIA";
                } else if (resultado == DERROTA) {
                    mensaje = modo_demo ? "DERROTA: todos los héroes murieron"
                                        : "DERROTA: tu héroe murió";
                    if (juego.modo == MODO_INFINITO) mensaje = "FIN DEL JUEGO: tu héroe murió";
                    titulo = "Script-Fury - DERROTA";
                } else {
                    mensaje = "Los héroes llegaron a su destino y ningún monstruo los persigue";
                    titulo = "Script-Fury - HÉROES A SALVO";
                }
                print_safe(&juego.print_mutex, "\n=== %s ===\n", mensaje);
                SDL_SetWindowTitle(juego.window, titulo);

                // Detener y esperar a todos los hilos; la ventana queda mostrando el estado final
                juego.resultado = resultado;
                juego.ticks_fin = SDL_GetTicks();
                escribir_flag(&juego.detener, 1);
                unir_threads(&juego);
                cerrar_puntaje(&juego);
                tick_fin = SDL_GetTicks();
            }
        }

        renderizar_juego(&juego);
        SDL_Delay(30); // ~33 FPS

        if (auto_cerrar && juego.pantalla == PANTALLA_JUEGO && juego.resultado != EN_CURSO
            && SDL_GetTicks() - tick_fin > 2000) {
            juego.running = 0;
        }
    }

    // Si se cerró la ventana antes de terminar la partida, avisar a los hilos y esperarlos
    escribir_flag(&juego.detener, 1);
    unir_threads(&juego);

    printf("\n=== SIMULACIÓN TERMINADA ===\n");

    liberar_juego(&juego);

    return EXIT_SUCCESS;
}