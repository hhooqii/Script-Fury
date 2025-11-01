#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>
#include <math.h>
#include <stdarg.h>
#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>

#define MOVING 0
#define FIGHTING 1
#define DEAD 2

#define PASIVO 0
#define ALERTA 1
#define MUERTO 2

#define MOVEMENT_DELAY 800000      // 0.8 segundos
#define ATTACK_DELAY 600000        // 0.6 segundos
#define LOCK_RETRY_DELAY 50000     // 0.05 segundos

// Configuración visual
#define WINDOW_WIDTH 1200
#define WINDOW_HEIGHT 800
#define CELL_SIZE 50
#define OFFSET_X 50
#define OFFSET_Y 50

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
    
    // SDL
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *heroe_texture;
    int running;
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

void dibujar_grid(DatosJuego *juego) {
    // Fondo negro
    SDL_SetRenderDrawColor(juego->renderer, 20, 20, 30, 255);
    SDL_RenderClear(juego->renderer);
    
    // Dibujar líneas del grid
    SDL_SetRenderDrawColor(juego->renderer, 60, 60, 70, 255);
    
    // Líneas verticales
    for (int x = 0; x <= juego->grid_width; x++) {
        int px = OFFSET_X + x * CELL_SIZE;
        SDL_RenderDrawLine(juego->renderer, px, OFFSET_Y, 
                          px, OFFSET_Y + juego->grid_height * CELL_SIZE);
    }
    
    // Líneas horizontales
    for (int y = 0; y <= juego->grid_height; y++) {
        int py = OFFSET_Y + y * CELL_SIZE;
        SDL_RenderDrawLine(juego->renderer, OFFSET_X, py,
                          OFFSET_X + juego->grid_width * CELL_SIZE, py);
    }
}

void dibujar_heroe(DatosJuego *juego, Heroe *h) {
    pthread_mutex_lock(&h->mutex);
    int x = h->current_x;
    int y = h->current_y;
    int hp = h->hp;
    int max_hp = h->max_hp;
    int estado = h->estado;
    pthread_mutex_unlock(&h->mutex);
    
    if (estado == DEAD) return;
    
    int px = OFFSET_X + x * CELL_SIZE;
    int py = OFFSET_Y + y * CELL_SIZE;
    
    // Dibujar la imagen del héroe
    SDL_Rect rect = {px + 5, py + 5, CELL_SIZE - 10, CELL_SIZE - 10};
    SDL_RenderCopy(juego->renderer, juego->heroe_texture, NULL, &rect);
    
    // Barra de HP
    if (max_hp > 0) {
        float hp_ratio = (float)hp / max_hp;
        int bar_width = (int)((CELL_SIZE - 10) * hp_ratio);
        
        // Fondo rojo
        SDL_Rect hp_bg = {px + 5, py + CELL_SIZE - 10, CELL_SIZE - 10, 5};
        SDL_SetRenderDrawColor(juego->renderer, 100, 0, 0, 255);
        SDL_RenderFillRect(juego->renderer, &hp_bg);
        
        // HP actual (verde)
        SDL_Rect hp_bar = {px + 5, py + CELL_SIZE - 10, bar_width, 5};
        SDL_SetRenderDrawColor(juego->renderer, 0, 255, 0, 255);
        SDL_RenderFillRect(juego->renderer, &hp_bar);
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
    pthread_mutex_unlock(&m->mutex);
    
    if (!is_alive) return;
    
    int px = OFFSET_X + x * CELL_SIZE;
    int py = OFFSET_Y + y * CELL_SIZE;
    
    // Color según estado
    if (estado == ALERTA) {
        SDL_SetRenderDrawColor(juego->renderer, 255, 80, 80, 255); // Rojo intenso
    } else {
        SDL_SetRenderDrawColor(juego->renderer, 200, 50, 50, 255); // Rojo oscuro
    }
    
    // Cuerpo del monstruo
    SDL_Rect rect = {px + 5, py + 5, CELL_SIZE - 10, CELL_SIZE - 10};
    SDL_RenderFillRect(juego->renderer, &rect);
    
    // Borde
    SDL_SetRenderDrawColor(juego->renderer, 255, 100, 100, 255);
    SDL_RenderDrawRect(juego->renderer, &rect);
    
    // Barra de HP
    if (max_hp > 0) {
        float hp_ratio = (float)hp / max_hp;
        int bar_width = (int)((CELL_SIZE - 10) * hp_ratio);
        
        SDL_Rect hp_bg = {px + 5, py + CELL_SIZE - 10, CELL_SIZE - 10, 5};
        SDL_SetRenderDrawColor(juego->renderer, 100, 0, 0, 255);
        SDL_RenderFillRect(juego->renderer, &hp_bg);
        
        SDL_Rect hp_bar = {px + 5, py + CELL_SIZE - 10, bar_width, 5};
        SDL_SetRenderDrawColor(juego->renderer, 0, 255, 0, 255);
        SDL_RenderFillRect(juego->renderer, &hp_bar);
    }
}

void renderizar_juego(DatosJuego *juego) {
    pthread_mutex_lock(&juego->render_mutex);
    
    dibujar_grid(juego);
    
    // Dibujar todos los monstruos
    for (int i = 0; i < juego->monster_count; i++) {
        dibujar_monstruo(juego, &juego->monstruos[i]);
    }
    
    // Dibujar todos los héroes
    for (int i = 0; i < juego->hero_count; i++) {
        dibujar_heroe(juego, &juego->heroes[i]);
    }
    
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
    
    juego->window = SDL_CreateWindow(
        "Juego de Héroes vs Monstruos",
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
        fprintf(stderr, "Error al crear renderer: %s\n", SDL_GetError());
        return 0;
    }
    
    //cargar la imagen kla PNG PNG PNG PNG
    SDL_Surface* surface = IMG_Load("heroe.png");
    if (!surface) {
        fprintf(stderr, "Error al cargar heroe.png: %s\n", IMG_GetError());
        return 0;
    }
    
    juego->heroe_texture = SDL_CreateTextureFromSurface(juego->renderer, surface);
    SDL_FreeSurface(surface);
    
    if (!juego->heroe_texture) {
        fprintf(stderr, "Error al crear textura: %s\n", SDL_GetError());
        return 0;
    }
    
    juego->running = 1;
    pthread_mutex_init(&juego->render_mutex, NULL);
    
    return 1;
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

    while (fgets(linea, sizeof(linea), archivo)) {
        if (strstr(linea, "_HP") && strstr(linea, "HERO_")) {
            int hero_num;
            sscanf(linea, "HERO_%d_HP", &hero_num);
            if (hero_num > juego->hero_count) {
                juego->hero_count = hero_num;
            }
        }
        else if (strncmp(linea, "MONSTER_COUNT", 13) == 0) {
            sscanf(linea, "MONSTER_COUNT %d", &juego->monster_count);
        }
    }
    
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
            int hero_num, hp;
            sscanf(linea, "HERO_%d_HP %d", &hero_num, &hp);
            int idx = hero_num - 1;
            if (idx >= 0 && idx < heroes_capacity) {
                juego->heroes[idx].hp = hp;
                juego->heroes[idx].max_hp = hp;
            }
        }
        else if (strstr(linea, "_ATTACK_DAMAGE") && strstr(linea, "HERO_")) {
            int hero_num, damage;
            sscanf(linea, "HERO_%d_ATTACK_DAMAGE %d", &hero_num, &damage);
            int idx = hero_num - 1;
            if (idx >= 0 && idx < heroes_capacity) {
                juego->heroes[idx].attack_damage = damage;
            }
        }
        else if (strstr(linea, "_ATTACK_RANGE") && strstr(linea, "HERO_")) {
            int hero_num, range;
            sscanf(linea, "HERO_%d_ATTACK_RANGE %d", &hero_num, &range);
            int idx = hero_num - 1;
            if (idx >= 0 && idx < heroes_capacity) {
                juego->heroes[idx].attack_range = range;
            }
        }
        else if (strstr(linea, "_START") && strstr(linea, "HERO_")) {
            int hero_num, x, y;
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
            int hero_num;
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
            int monster_num, hp;
            sscanf(linea, "MONSTER_%d_HP %d", &monster_num, &hp);
            int idx = monster_num - 1;
            if (idx >= 0 && idx < monsters_capacity) {
                juego->monstruos[idx].hp = hp;
                juego->monstruos[idx].max_hp = hp;
            }
        }
        else if (strstr(linea, "_ATTACK_DAMAGE") && strstr(linea, "MONSTER_")) {
            int monster_num, damage;
            sscanf(linea, "MONSTER_%d_ATTACK_DAMAGE %d", &monster_num, &damage);
            int idx = monster_num - 1;
            if (idx >= 0 && idx < monsters_capacity) {
                juego->monstruos[idx].attack_damage = damage;
            }
        }
        else if (strstr(linea, "_VISION_RANGE") && strstr(linea, "MONSTER_")) {
            int monster_num, vision;
            sscanf(linea, "MONSTER_%d_VISION_RANGE %d", &monster_num, &vision);
            int idx = monster_num - 1;
            if (idx >= 0 && idx < monsters_capacity) {
                juego->monstruos[idx].vision_range = vision;
            }
        }
        else if (strstr(linea, "_ATTACK_RANGE") && strstr(linea, "MONSTER_")) {
            int monster_num, range;
            sscanf(linea, "MONSTER_%d_ATTACK_RANGE %d", &monster_num, &range);
            int idx = monster_num - 1;
            if (idx >= 0 && idx < monsters_capacity) {
                juego->monstruos[idx].attack_range = range;
            }
        }
        else if (strstr(linea, "_COORDS") && strstr(linea, "MONSTER_")) {
            int monster_num, x, y;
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
    
    int grid_size = juego->grid_width * juego->grid_height;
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
                pthread_mutex_lock(&juego->print_mutex);
                printf("[MONSTRUO %d] Alertado por MONSTRUO %d\n", m->id, alertador->id);
                pthread_mutex_unlock(&juego->print_mutex);
            } else {
                pthread_mutex_unlock(&m->mutex);
            }
        } else {
            pthread_mutex_unlock(&m->mutex);
        }
    }
}

void* thread_heroe(void *arg) {
    ThreadData *data = (ThreadData*)arg;
    DatosJuego *juego = data->juego;
    int hero_id = data->entity_id;
    Heroe *heroe = &juego->heroes[hero_id];
    
    int inicial_idx = get_grid_index(heroe->current_x, heroe->current_y, juego->grid_width);
    
    while (pthread_mutex_trylock(&juego->grid_mutexes[inicial_idx]) != 0) {
        usleep(LOCK_RETRY_DELAY);
    }
    
    pthread_mutex_lock(&juego->print_mutex);
    printf("[HEROE %d] Comienza en (%d, %d)\n", 
           heroe->id, heroe->current_x, heroe->current_y);
    pthread_mutex_unlock(&juego->print_mutex);
    
    for (int i = 0; i < heroe->path_length; i++) {
        pthread_mutex_lock(&heroe->mutex);
        if (heroe->estado == DEAD) {
            pthread_mutex_unlock(&heroe->mutex);
            break;
        }
        pthread_mutex_unlock(&heroe->mutex);
        
        int nueva_x = heroe->path[i].x;
        int nueva_y = heroe->path[i].y;
        
        if (!coords_validas(nueva_x, nueva_y, juego->grid_width, juego->grid_height)) {
            continue;
        }
        
        int vieja_x = heroe->current_x;
        int vieja_y = heroe->current_y;
        int viejo_idx = get_grid_index(vieja_x, vieja_y, juego->grid_width);
        int nuevo_idx = get_grid_index(nueva_x, nueva_y, juego->grid_width);
        
        if (viejo_idx != nuevo_idx) {
            int intentos = 0;
            while (pthread_mutex_trylock(&juego->grid_mutexes[nuevo_idx]) != 0) {
                usleep(LOCK_RETRY_DELAY);
                intentos++;
                if (intentos > 20) {
                    intentos = 0;
                    usleep(MOVEMENT_DELAY);
                }
            }
            
            heroe->current_x = nueva_x;
            heroe->current_y = nueva_y;
            
            pthread_mutex_unlock(&juego->grid_mutexes[viejo_idx]);
        } else {
            heroe->current_x = nueva_x;
            heroe->current_y = nueva_y;
        }
        
        usleep(MOVEMENT_DELAY);
        
        int hay_monstruos_en_rango = 0;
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
                        int hp_despues = m->hp;
                        
                        if (m->hp <= 0) {
                            m->hp = 0;
                            m->is_alive = 0;
                            m->estado = MUERTO;
                            pthread_mutex_unlock(&m->mutex);
                            
                            pthread_mutex_lock(&juego->print_mutex);
                            printf("[HEROE %d] Ataca a MONSTRUO %d (HP: %d -> %d) ¡MUERTO!\n", 
                                   heroe->id, m->id, hp_antes, hp_despues);
                            pthread_mutex_unlock(&juego->print_mutex);
                        } else {
                            pthread_mutex_unlock(&m->mutex);
                            
                            pthread_mutex_lock(&juego->print_mutex);
                            printf("[HEROE %d] Ataca a MONSTRUO %d (HP: %d -> %d)\n", 
                                   heroe->id, m->id, hp_antes, hp_despues);
                            pthread_mutex_unlock(&juego->print_mutex);
                        }
                        
                        usleep(ATTACK_DELAY);
                        break;
                    } else {
                        pthread_mutex_unlock(&m->mutex);
                    }
                } else {
                    pthread_mutex_unlock(&m->mutex);
                }
            }
            
            pthread_mutex_lock(&heroe->mutex);
            if (heroe->hp <= 0) {
                heroe->estado = DEAD;
                pthread_mutex_unlock(&heroe->mutex);
                
                pthread_mutex_lock(&juego->print_mutex);
                printf("[HEROE %d] Ha muerto\n", heroe->id);
                pthread_mutex_unlock(&juego->print_mutex);
                
                int current_idx = get_grid_index(heroe->current_x, heroe->current_y, juego->grid_width);
                pthread_mutex_unlock(&juego->grid_mutexes[current_idx]);
                
                free(data);
                return NULL;
            }
            pthread_mutex_unlock(&heroe->mutex);
            
        } while (hay_monstruos_en_rango);
    }
    
    pthread_mutex_lock(&heroe->mutex);
    if (heroe->estado != DEAD) {
        pthread_mutex_unlock(&heroe->mutex);
        pthread_mutex_lock(&juego->print_mutex);
        printf("[HEROE %d] Ha llegado a su destino\n", heroe->id);
        pthread_mutex_unlock(&juego->print_mutex);
    } else {
        pthread_mutex_unlock(&heroe->mutex);
    }
    
    int final_idx = get_grid_index(heroe->current_x, heroe->current_y, juego->grid_width);
    pthread_mutex_unlock(&juego->grid_mutexes[final_idx]);
    
    free(data);
    return NULL;
}

void* thread_monstruo(void *arg) {
    ThreadData *data = (ThreadData*)arg;
    DatosJuego *juego = data->juego;
    int monster_id = data->entity_id;
    Monstruo *monstruo = &juego->monstruos[monster_id];
    
    int inicial_idx = get_grid_index(monstruo->current_x, monstruo->current_y, juego->grid_width);
    
    while (pthread_mutex_trylock(&juego->grid_mutexes[inicial_idx]) != 0) {
        usleep(LOCK_RETRY_DELAY);
    }
    
    pthread_mutex_lock(&juego->print_mutex);
    printf("[MONSTRUO %d] Comienza en (%d, %d)\n", 
           monstruo->id, monstruo->current_x, monstruo->current_y);
    pthread_mutex_unlock(&juego->print_mutex);
    
    while (1) {
        pthread_mutex_lock(&monstruo->mutex);
        
        if (!monstruo->is_alive) {
            pthread_mutex_unlock(&monstruo->mutex);
            
            int current_idx = get_grid_index(monstruo->current_x, monstruo->current_y, juego->grid_width);
            pthread_mutex_unlock(&juego->grid_mutexes[current_idx]);
            break;
        }
        
        if (monstruo->estado == PASIVO) {
            pthread_mutex_unlock(&monstruo->mutex);
            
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
                        
                        pthread_mutex_lock(&juego->print_mutex);
                        printf("[MONSTRUO %d] ¡Detecta a HEROE %d!\n", 
                               monstruo->id, h->id);
                        pthread_mutex_unlock(&juego->print_mutex);
                        
                        alertar_monstruos(monstruo, juego);
                        heroe_detectado = 1;
                        break;
                    }
                }
            }
            
            if (!heroe_detectado) {
                usleep(MOVEMENT_DELAY);
            }
        }
        else if (monstruo->estado == ALERTA) {
            pthread_mutex_unlock(&monstruo->mutex);
            
            Heroe *objetivo = encontrar_heroe_mas_cercano(monstruo, juego);
            
            if (objetivo == NULL) {
                int current_idx = get_grid_index(monstruo->current_x, monstruo->current_y, juego->grid_width);
                pthread_mutex_unlock(&juego->grid_mutexes[current_idx]);
                break;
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
                int hp_despues = objetivo->hp;
                
                if (objetivo->hp <= 0) {
                    objetivo->hp = 0;
                    objetivo->estado = DEAD;
                    pthread_mutex_unlock(&objetivo->mutex);
                    
                    pthread_mutex_lock(&juego->print_mutex);
                    printf("[MONSTRUO %d] Ataca a HEROE %d (HP: %d -> %d) ¡DERROTADO!\n", 
                           monstruo->id, objetivo->id, hp_antes, hp_despues);
                    pthread_mutex_unlock(&juego->print_mutex);
                } else {
                    pthread_mutex_unlock(&objetivo->mutex);
                    
                    pthread_mutex_lock(&juego->print_mutex);
                    printf("[MONSTRUO %d] Ataca a HEROE %d (HP: %d -> %d)\n", 
                           monstruo->id, objetivo->id, hp_antes, hp_despues);
                    pthread_mutex_unlock(&juego->print_mutex);
                }
                
                usleep(ATTACK_DELAY);
            }
            else {
                int old_x = monstruo->current_x;
                int old_y = monstruo->current_y;
                int new_x = old_x;
                int new_y = old_y;
                
                if (old_x < obj_x) {
                    new_x++;
                } else if (old_x > obj_x) {
                    new_x--;
                } else if (old_y < obj_y) {
                    new_y++;
                } else if (old_y > obj_y) {
                    new_y--;
                }
                
                if (coords_validas(new_x, new_y, juego->grid_width, juego->grid_height)) {
                    int viejo_idx = get_grid_index(old_x, old_y, juego->grid_width);
                    int nuevo_idx = get_grid_index(new_x, new_y, juego->grid_width);
                    
                    if (viejo_idx != nuevo_idx) {
                        int intentos = 0;
                        while (pthread_mutex_trylock(&juego->grid_mutexes[nuevo_idx]) != 0) {
                            usleep(LOCK_RETRY_DELAY);
                            intentos++;
                            if (intentos > 20) {
                                intentos = 0;
                                usleep(MOVEMENT_DELAY);
                            }
                        }
                        
                        monstruo->current_x = new_x;
                        monstruo->current_y = new_y;
                        
                        pthread_mutex_unlock(&juego->grid_mutexes[viejo_idx]);
                    }
                }
                
                usleep(MOVEMENT_DELAY);
            }
        } else {
            pthread_mutex_unlock(&monstruo->mutex);
        }
    }
    
    free(data);
    return NULL;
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

void liberar_juego(DatosJuego *juego) {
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
    
    pthread_mutex_destroy(&juego->print_mutex);
    pthread_mutex_destroy(&juego->render_mutex);
    
    // Liberar texturas ANTES de destruir el renderer
    if (juego->heroe_texture) {
        SDL_DestroyTexture(juego->heroe_texture);
        juego->heroe_texture = NULL;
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

int main(int argc, char *argv[]) {
    if (argc != 2) {
        fprintf(stderr, "Uso: %s <archivo_configuracion>\n", argv[0]);
        return EXIT_FAILURE;
    }
    
    DatosJuego juego;
    pthread_mutex_init(&juego.print_mutex, NULL);
    
    leer_configuracion(argv[1], &juego);
    
    if (!inicializar_sdl(&juego)) {
        fprintf(stderr, "Error al inicializar SDL2\n");
        return EXIT_FAILURE;
    }
    
    printf("=== INICIANDO SIMULACIÓN ===\n");
    printf("Grid: %dx%d\n", juego.grid_width, juego.grid_height);
    printf("Héroes: %d (Azul)\n", juego.hero_count);
    printf("Monstruos: %d (Rojo)\n\n", juego.monster_count);
    
    // Crear threads de héroes
    for (int i = 0; i < juego.hero_count; i++) {
        ThreadData *data = (ThreadData*)malloc(sizeof(ThreadData));
        data->juego = &juego;
        data->entity_id = i;
        pthread_create(&juego.heroes[i].thread, NULL, thread_heroe, data);
    }
    
    // Crear threads de monstruos
    for (int i = 0; i < juego.monster_count; i++) {
        ThreadData *data = (ThreadData*)malloc(sizeof(ThreadData));
        data->juego = &juego;
        data->entity_id = i;
        pthread_create(&juego.monstruos[i].thread, NULL, thread_monstruo, data);
    }
    
    // Loop principal SDL
    SDL_Event event;
    while (juego.running) {
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) {
                juego.running = 0;
            }
            if (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_ESCAPE) {
                juego.running = 0;
            }
        }
        
        renderizar_juego(&juego);
        SDL_Delay(50); // 20 FPS
    }
    
    // Esperar a que todos los threads terminen
    for (int i = 0; i < juego.hero_count; i++) {
        pthread_join(juego.heroes[i].thread, NULL);
    }
    
    for (int i = 0; i < juego.monster_count; i++) {
        pthread_join(juego.monstruos[i].thread, NULL);
    }
    
    printf("\n=== SIMULACIÓN TERMINADA ===\n");
    
    liberar_juego(&juego);
    
    return EXIT_SUCCESS;
}