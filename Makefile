CXX      ?= g++
CXXFLAGS ?= -Wall -Wextra -g -O2
SDL_CFLAGS := $(shell sdl2-config --cflags)
SDL_LIBS   := $(shell sdl2-config --libs) -lSDL2_image

all: game2

game2: game2.cpp
	$(CXX) $(CXXFLAGS) $(SDL_CFLAGS) $< -o $@ $(SDL_LIBS) -lpthread

run: game2
	./game2 config.txt

run-grande: game2
	./game2 ejemplo3.txt

run-demo: game2
	./game2 config.txt --demo

run-aleatorio: game2
	./game2 aleatorio.txt

clean:
	rm -f game2

.PHONY: all run run-grande run-demo run-aleatorio clean
