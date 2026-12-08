#ifndef DUNGEON_PARTY_RENDERER_H
#define DUNGEON_PARTY_RENDERER_H

#include <string>
#include <vector>
#include <glad/glad.h>
#include "Types.h"

class Match;

// One picture of a character, cropped to its visible (non-transparent) pixels.
// All sizes are in pixels of the ORIGINAL file, whatever resolution the texture was shrunk to, so the
// frames of one animation line up. ref* is the figure box that gets fitted into the character slot:
// by default the picture's own visible box; an animation sets every frame to the box of its first frame.
struct Sprite {
    GLuint tex = 0;
    float x = 0, y = 0, w = 0, h = 0;          // where the cropped texture sits in the original canvas
    float refX = 0, refY = 0, refW = 1, refH = 1;
};

// CPU half of loading a sprite (thread safe): decode, crop to the visible pixels, shrink so the crop is
// at most maxHeight pixels tall. The GPU half (UploadSprite) must run on the thread that owns OpenGL.
struct SpriteImage {
    std::vector<unsigned char> rgba;
    int texW = 0, texH = 0;
    Sprite geometry;
};
bool DecodeSprite(const char* filename, SpriteImage& out, int maxHeight = 512);
Sprite UploadSprite(const SpriteImage& image);

struct Character {
    std::string name;
    int health;
    int maxHealth;
    int mana;
    int maxMana;
    GLuint textureID = 0;
    int buffTurns = 0;
    const Sprite* sprite = nullptr;  // when set, drawn instead of textureID: fitted to its figure, effects may overflow
    float clipMinX = 0, clipMinY = 0, clipMaxX = 0, clipMaxY = 0; // area the overflow may use (the battlefield)
};


enum class LobbyRole { None, Warrior, Healer, Wizard, DM };
struct LobbyPlayer {
    std::string name;
    LobbyRole role;
};

// decoupled from card.h, graphics stay independent of the game engine rules.
struct CardView {
    std::string name;
    int manaCost;
    HeroEffect effect;
    int value;
    GLuint textureID = 0;     // card artwork (0 = text only)
    std::string effectText;   // overrides the generated effect line when not empty (e.g. DM cards)
};

enum class Screen { Start, Menu, Lobby, Battle};

bool LoadTextureFromFile(const char* filename, GLuint* out_texture, int* out_width, int* out_height);
bool drawCharacter(const Character& c, float scale = 1.0f, bool highlighted = false);
bool drawCard(const CardView& c, bool playable, bool selected);
void drawTurnIndicator(const Match& match);
class Renderer {
};

#endif // DUNGEON_PARTY_RENDERER_H