#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

// ============================================================================
// Constants
// ============================================================================
constexpr int WIN_W = 1024;
constexpr int WIN_H = 640;
constexpr int HORIZON_Y = 230;
constexpr int ROAD_ROWS = WIN_H - HORIZON_Y;

constexpr float TARGET_FPS = 60.0f;
constexpr float FIXED_DT = 1.0f / TARGET_FPS;

constexpr float MAX_SPEED = 240.0f;
constexpr float ACCEL_RATE = 115.0f;
constexpr float BRAKE_RATE = 190.0f;
constexpr float FRICTION = 40.0f;
constexpr float OFFROAD_DRAG = 140.0f;
constexpr float OFFROAD_MAX_SPEED = 85.0f;
constexpr float STEER_SPEED = 1.85f;

constexpr int TRACK_LENGTH = 600;
constexpr float SEGMENT_LEN = 12.0f;
constexpr float DRAW_DISTANCE = 180.0f;

// ============================================================================
// Structs
// ============================================================================
enum class GameState { Title, Playing, Paused, GameOver };
enum class PropType { None, Tree, Pole };

struct Segment {
    float curve = 0.0f;
    float hill = 0.0f;
    PropType leftProp = PropType::None;
    PropType rightProp = PropType::None;
};

struct Car {
    float x = 0.0f;
    float z = 0.0f;
    float speed = 0.0f;
    int lane = 0;
    bool active = false;
    bool nearMissed = false;
    COLORREF color = RGB(0, 190, 255);
};

struct Input {
    bool left = false;
    bool right = false;
    bool up = false;
    bool down = false;
    bool pausePressed = false;
    bool restartPressed = false;
    bool escPressed = false;
};

struct Game {
    GameState state = GameState::Title;
    std::vector<Segment> track;
    std::vector<Car> traffic;
    Car player;

    float distance = 0.0f;
    int score = 0;
    int bestScore = 0;
    int lives = 3;
    float elapsedPlayTime = 0.0f;
    float uiTime = 0.0f;
    float spawnTimer = 0.0f;
    float hitFlashTimer = 0.0f;
    float steerVisual = 0.0f;
    int difficultyLevel = 1;

    bool prevP = false;
    bool prevR = false;
    unsigned int rngState = 0x13579BDFu;
};

// ============================================================================
// Utilities & Persistence
// ============================================================================
inline float clampf(float v, float lo, float hi) {
    return std::max(lo, std::min(v, hi));
}

inline unsigned int nextRand(unsigned int& s) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

inline float randFloat(unsigned int& s, float lo, float hi) {
    return lo + (nextRand(s) & 0xFFFF) / 65535.0f * (hi - lo);
}

int loadBestScore() {
    std::ifstream in("highscore.txt");
    int best = 0;
    if (in >> best && best > 0) return best;
    return 0;
}

void saveBestScore(int best) {
    std::ofstream out("highscore.txt", std::ios::trunc);
    if (out) out << best << "\n";
}

// ============================================================================
// Track Generation
// ============================================================================
void generateTrack(std::vector<Segment>& track) {
    track.assign(TRACK_LENGTH, Segment{});
    for (int i = 0; i < TRACK_LENGTH; ++i) {
        Segment& seg = track[i];
        if (i >= 40 && i < 110)       seg.curve = 0.55f;
        else if (i >= 140 && i < 210) seg.curve = -0.70f;
        else if (i >= 250 && i < 310) seg.curve = 0.45f;
        else if (i >= 350 && i < 430) seg.curve = -0.60f;
        else if (i >= 470 && i < 550) seg.curve = 0.80f;

        if (i >= 70 && i < 190) {
            seg.hill = std::sin((i - 70) * 0.052f) * 28.0f;
        } else if (i >= 280 && i < 420) {
            seg.hill = std::sin((i - 280) * 0.045f) * 34.0f;
        } else if (i >= 460 && i < 580) {
            seg.hill = std::cos((i - 460) * 0.052f) * 24.0f;
        }

        if (i % 6 == 0) {
            seg.leftProp = (i % 12 == 0) ? PropType::Tree : PropType::Pole;
            seg.rightProp = (i % 12 == 0) ? PropType::Pole : PropType::Tree;
        }
    }
}

void resetGame(Game& g) {
    g.player = Car{};
    g.player.color = RGB(235, 45, 65);
    g.traffic.assign(18, Car{});
    g.distance = 0.0f;
    g.score = 0;
    g.lives = 3;
    g.elapsedPlayTime = 0.0f;
    g.spawnTimer = 0.8f;
    g.hitFlashTimer = 0.0f;
    g.steerVisual = 0.0f;
    g.difficultyLevel = 1;
}

// ============================================================================
// Input
// ============================================================================
Input pollInput(Game& g) {
    Input in;
    in.left  = (GetAsyncKeyState('A') & 0x8000) || (GetAsyncKeyState(VK_LEFT) & 0x8000);
    in.right = (GetAsyncKeyState('D') & 0x8000) || (GetAsyncKeyState(VK_RIGHT) & 0x8000);
    in.up    = (GetAsyncKeyState('W') & 0x8000) || (GetAsyncKeyState(VK_UP) & 0x8000);
    in.down  = (GetAsyncKeyState('S') & 0x8000) || (GetAsyncKeyState(VK_DOWN) & 0x8000);
    in.escPressed = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;

    bool pNow = (GetAsyncKeyState('P') & 0x8000) != 0;
    bool rNow = (GetAsyncKeyState('R') & 0x8000) != 0;
    in.pausePressed = pNow && !g.prevP;
    in.restartPressed = rNow && !g.prevR;
    g.prevP = pNow;
    g.prevR = rNow;
    return in;
}

// ============================================================================
// Update
// ============================================================================
void spawnTraffic(Game& g) {
    static const COLORREF colors[4] = {
        RGB(0, 195, 255), RGB(255, 195, 0), RGB(170, 90, 255), RGB(80, 235, 140)
    };
    for (Car& c : g.traffic) {
        if (!c.active) {
            static const int lanes[3] = {-1, 0, 1};
            c.lane = lanes[nextRand(g.rngState) % 3];
            c.x = c.lane * 0.55f;
            c.z = g.distance + DRAW_DISTANCE - 10.0f;
            float baseTrafficSpeed = 65.0f + g.difficultyLevel * 12.0f;
            c.speed = clampf(baseTrafficSpeed + randFloat(g.rngState, -15.0f, 25.0f), 50.0f, 175.0f);
            c.active = true;
            c.nearMissed = false;
            c.color = colors[nextRand(g.rngState) % 4];
            break;
        }
    }
}

void updateGame(Game& g, const Input& in, float dt) {
    g.uiTime += dt;

    if (g.state == GameState::Title) {
        g.distance += 18.0f * dt; // Animated background road on title screen
        if (in.up || in.restartPressed) {
            resetGame(g);
            g.state = GameState::Playing;
        }
        return;
    }

    if (g.state == GameState::GameOver) {
        if (in.restartPressed) {
            resetGame(g);
            g.state = GameState::Playing;
        }
        return;
    }

    if (in.pausePressed) {
        g.state = (g.state == GameState::Playing) ? GameState::Paused : GameState::Playing;
        return;
    }

    if (g.state == GameState::Paused) return;

    g.elapsedPlayTime += dt;
    g.difficultyLevel = 1 + static_cast<int>(g.elapsedPlayTime / 30.0f);
    if (g.hitFlashTimer > 0.0f) g.hitFlashTimer = std::max(0.0f, g.hitFlashTimer - dt);

    if (in.up) {
        g.player.speed += ACCEL_RATE * dt;
    } else if (in.down) {
        g.player.speed -= BRAKE_RATE * dt;
    } else {
        g.player.speed -= FRICTION * dt;
    }

    bool offRoad = std::fabs(g.player.x) > 1.0f;
    if (offRoad && g.player.speed > OFFROAD_MAX_SPEED) {
        g.player.speed = std::max(OFFROAD_MAX_SPEED, g.player.speed - OFFROAD_DRAG * dt);
    }

    float maxSpd = MAX_SPEED + (g.difficultyLevel - 1) * 10.0f;
    g.player.speed = clampf(g.player.speed, 0.0f, maxSpd);

    float speedRatio = g.player.speed / MAX_SPEED;
    float targetSteer = 0.0f;
    if (in.left)  { g.player.x -= STEER_SPEED * (0.35f + 0.65f * speedRatio) * dt; targetSteer = -1.0f; }
    if (in.right) { g.player.x += STEER_SPEED * (0.35f + 0.65f * speedRatio) * dt; targetSteer = 1.0f; }
    g.steerVisual += (targetSteer - g.steerVisual) * std::min(1.0f, dt * 10.0f);

    int segIdx = static_cast<int>(g.distance / SEGMENT_LEN) % TRACK_LENGTH;
    float curve = g.track[segIdx].curve;
    g.player.x -= curve * speedRatio * 0.75f * dt;
    g.player.x = clampf(g.player.x, -1.65f, 1.65f);

    float prevDist = g.distance;
    g.distance += (g.player.speed * 0.28f) * dt;
    g.score += static_cast<int>((g.distance - prevDist) * 2.0f);

    g.spawnTimer -= dt;
    float spawnInterval = clampf(1.55f - g.difficultyLevel * 0.16f, 0.45f, 1.55f);
    if (g.spawnTimer <= 0.0f) {
        spawnTraffic(g);
        g.spawnTimer = spawnInterval * randFloat(g.rngState, 0.75f, 1.25f);
    }

    for (Car& c : g.traffic) {
        if (!c.active) continue;
        c.z += (c.speed * 0.28f) * dt;

        float dz = c.z - g.distance;
        if (dz < -15.0f) {
            c.active = false;
            continue;
        }

        float dx = std::fabs(c.x - g.player.x);
        if (dz >= 0.0f && dz < 7.5f && dx < 0.34f) {
            c.active = false;
            g.player.speed = 18.0f;
            g.lives--;
            g.hitFlashTimer = 0.7f;
            if (g.lives <= 0) {
                g.lives = 0;
                if (g.score > g.bestScore) {
                    g.bestScore = g.score;
                    saveBestScore(g.bestScore);
                }
                g.state = GameState::GameOver;
                return;
            }
        } else if (!c.nearMissed && dz >= 0.0f && dz < 8.0f && dx >= 0.34f && dx < 0.62f && g.player.speed > 80.0f) {
            c.nearMissed = true;
            g.score += 50;
        }
    }

    if (g.score > g.bestScore) g.bestScore = g.score;
}

// ============================================================================
// Fast Pixel Buffer & GDI Helpers
// ============================================================================
inline uint32_t toBgra(COLORREF c) {
    return (static_cast<uint32_t>(GetRValue(c)) << 16) |
           (static_cast<uint32_t>(GetGValue(c)) << 8)  |
           static_cast<uint32_t>(GetBValue(c));
}

inline void fillPixelRect(uint32_t* pixels, int x, int y, int w, int h, uint32_t col) {
    int x0 = std::max(0, x);
    int y0 = std::max(0, y);
    int x1 = std::min(WIN_W, x + w);
    int y1 = std::min(WIN_H, y + h);
    for (int py = y0; py < y1; ++py) {
        uint32_t* row = pixels + py * WIN_W;
        for (int px = x0; px < x1; ++px) row[px] = col;
    }
}

void fillRect(HDC hdc, int x, int y, int w, int h, COLORREF col) {
    if (w <= 0 || h <= 0) return;
    RECT r = {x, y, x + w, y + h};
    SetDCBrushColor(hdc, col);
    FillRect(hdc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void drawTextCentered(HDC hdc, int cx, int y, const char* text, COLORREF col, int size, bool bold = true) {
    HFONT font = CreateFontA(size, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_OUTLINE_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, "Segoe UI");
    HFONT old = static_cast<HFONT>(SelectObject(hdc, font));
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, col);
    SIZE sz{};
    GetTextExtentPoint32A(hdc, text, static_cast<int>(std::strlen(text)), &sz);
    TextOutA(hdc, cx - sz.cx / 2, y, text, static_cast<int>(std::strlen(text)));
    SelectObject(hdc, old);
    DeleteObject(font);
}

void renderSky(HDC hdc, uint32_t* pixels, const Game& g) {
    // Sunset gradient sky
    int bands = 16;
    int bandH = HORIZON_Y / bands + 1;
    for (int i = 0; i < bands; ++i) {
        float t = static_cast<float>(i) / bands;
        int r = static_cast<int>(18 + t * 90);
        int gr = static_cast<int>(20 + t * 35);
        int b = static_cast<int>(65 + t * 50);
        fillPixelRect(pixels, 0, i * bandH, WIN_W, bandH, toBgra(RGB(r, gr, b)));
    }

    // Animated glowing sun
    int sunX = WIN_W - 220 - static_cast<int>(g.player.x * 25.0f);
    int sunY = 95;
    HGDIOBJ oldBr = SelectObject(hdc, GetStockObject(DC_BRUSH));
    HGDIOBJ oldPen = SelectObject(hdc, GetStockObject(NULL_PEN));
    SetDCBrushColor(hdc, RGB(255, 190, 55));
    Ellipse(hdc, sunX - 48, sunY - 48, sunX + 48, sunY + 48);

    // Parallax mountains
    SetDCBrushColor(hdc, RGB(32, 34, 62));
    int shift = static_cast<int>(g.player.x * 60.0f);
    for (int i = -1; i < 8; ++i) {
        int bx = i * 180 - (shift % 180);
        POINT pts[3] = {{bx, HORIZON_Y}, {bx + 90, HORIZON_Y - 75}, {bx + 180, HORIZON_Y}};
        Polygon(hdc, pts, 3);
    }
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
}

void renderRoadAndProps(HDC hdc, uint32_t* pixels, const Game& g) {
    float curveAccum = 0.0f;
    float curveDelta = 0.0f;

    for (int row = 0; row < ROAD_ROWS; row += 2) {
        int y = HORIZON_Y + row;
        float perspective = static_cast<float>(row + 1) / static_cast<float>(ROAD_ROWS);
        float zDist = 1.0f / (perspective + 0.05f);
        float worldZ = g.distance + zDist * 10.0f;

        int segIdx = static_cast<int>(worldZ / SEGMENT_LEN) % TRACK_LENGTH;
        if (segIdx < 0) segIdx += TRACK_LENGTH;
        const Segment& seg = g.track[segIdx];

        curveDelta += seg.curve * 0.032f;
        curveAccum += curveDelta * (1.0f - perspective * 0.35f);

        int hillOffset = static_cast<int>(seg.hill * (1.0f - perspective) * 0.5f);
        int drawY = std::max(HORIZON_Y, std::min(WIN_H - 2, y + hillOffset));

        float roadHalfW = 28.0f + perspective * 360.0f;
        float rumbleW = std::max(4.0f, perspective * 26.0f);
        float centerX = WIN_W * 0.5f - g.player.x * perspective * 310.0f + curveAccum * 16.0f;

        int leftRoad = static_cast<int>(centerX - roadHalfW);
        int rightRoad = static_cast<int>(centerX + roadHalfW);
        int leftRumble = static_cast<int>(leftRoad - rumbleW);
        int rightRumble = static_cast<int>(rightRoad + rumbleW);

        bool stripe = (static_cast<int>(worldZ / 6.0f) % 2) == 0;
        uint32_t grassCol  = toBgra(stripe ? RGB(26, 130, 52) : RGB(20, 108, 42));
        uint32_t rumbleCol = toBgra(stripe ? RGB(230, 45, 50) : RGB(240, 240, 245));
        uint32_t roadCol   = toBgra(stripe ? RGB(58, 60, 68)  : RGB(48, 50, 58));

        fillPixelRect(pixels, 0, drawY, WIN_W, 3, grassCol);
        fillPixelRect(pixels, leftRumble, drawY, rightRumble - leftRumble, 3, rumbleCol);
        fillPixelRect(pixels, leftRoad, drawY, rightRoad - leftRoad, 3, roadCol);

        if (stripe) {
            int laneW = std::max(2, static_cast<int>(perspective * 8.0f));
            int d1 = static_cast<int>(centerX - roadHalfW * 0.33f);
            int d2 = static_cast<int>(centerX + roadHalfW * 0.33f);
            uint32_t laneCol = toBgra(RGB(245, 220, 90));
            fillPixelRect(pixels, d1 - laneW / 2, drawY, laneW, 3, laneCol);
            fillPixelRect(pixels, d2 - laneW / 2, drawY, laneW, 3, laneCol);
        }

        // Roadside props
        if (row % 24 == 0 && (seg.leftProp != PropType::None || seg.rightProp != PropType::None)) {
            int scale = std::max(8, static_cast<int>(perspective * 64.0f));
            auto drawProp = [&](int px, PropType pt) {
                if (pt == PropType::Tree) {
                    fillRect(hdc, px - scale / 6, drawY - scale, scale / 3, scale, RGB(110, 70, 35));
                    HGDIOBJ oldBr = SelectObject(hdc, GetStockObject(DC_BRUSH));
                    HGDIOBJ oldPen = SelectObject(hdc, GetStockObject(NULL_PEN));
                    SetDCBrushColor(hdc, RGB(25, 165, 65));
                    Ellipse(hdc, px - scale / 2, drawY - scale - scale / 2, px + scale / 2, drawY - scale / 3);
                    SelectObject(hdc, oldBr);
                    SelectObject(hdc, oldPen);
                } else if (pt == PropType::Pole) {
                    fillRect(hdc, px - 2, drawY - scale, 4, scale, RGB(200, 200, 210));
                    fillRect(hdc, px - scale / 3, drawY - scale, scale * 2 / 3, 4, RGB(255, 215, 70));
                }
            };
            if (seg.leftProp != PropType::None)  drawProp(leftRumble - scale, seg.leftProp);
            if (seg.rightProp != PropType::None) drawProp(rightRumble + scale, seg.rightProp);
        }
    }
}

void drawCarSprite(HDC hdc, int cx, int bottomY, int w, int h, COLORREF bodyCol, bool brakeLights) {
    int x = cx - w / 2;
    int y = bottomY - h;
    // Shadow
    fillRect(hdc, x - 4, bottomY - h / 6, w + 8, h / 5, RGB(20, 20, 25));
    // Tires
    fillRect(hdc, x - 3, bottomY - h / 2, w / 6 + 3, h / 2, RGB(18, 18, 22));
    fillRect(hdc, x + w - w / 6, bottomY - h / 2, w / 6 + 3, h / 2, RGB(18, 18, 22));
    // Body
    fillRect(hdc, x, y + h / 3, w, h * 2 / 3 - 4, bodyCol);
    // Cabin / windshield
    fillRect(hdc, x + w / 6, y, w * 2 / 3, h / 2, RGB(45, 65, 95));
    // Tail lights
    COLORREF tail = brakeLights ? RGB(255, 30, 30) : RGB(180, 30, 30);
    fillRect(hdc, x + 4, bottomY - h / 3, w / 5, h / 7, tail);
    fillRect(hdc, x + w - w / 5 - 4, bottomY - h / 3, w / 5, h / 7, tail);
}

void renderTraffic(HDC hdc, const Game& g) {
    std::vector<const Car*> visible;
    for (const Car& c : g.traffic) {
        if (!c.active) continue;
        float dz = c.z - g.distance;
        if (dz > 2.0f && dz < DRAW_DISTANCE) visible.push_back(&c);
    }
    std::sort(visible.begin(), visible.end(), [](const Car* a, const Car* b) {
        return a->z > b->z;
    });

    for (const Car* c : visible) {
        float dz = c->z - g.distance;
        float perspective = clampf(10.0f / (dz + 5.0f), 0.05f, 1.0f);
        int y = HORIZON_Y + static_cast<int>(perspective * (ROAD_ROWS - 20));
        float roadHalfW = 28.0f + perspective * 360.0f;
        float centerX = WIN_W * 0.5f - g.player.x * perspective * 310.0f;
        int carX = static_cast<int>(centerX + c->x * roadHalfW);

        int w = std::max(14, static_cast<int>(perspective * 115.0f));
        int h = std::max(10, static_cast<int>(perspective * 68.0f));
        drawCarSprite(hdc, carX, y, w, h, c->color, false);
    }
}

void renderPlayer(HDC hdc, const Game& g, const Input& in) {
    bool flash = (g.hitFlashTimer > 0.0f) && (static_cast<int>(g.hitFlashTimer * 18.0f) % 2 == 0);
    COLORREF col = flash ? RGB(255, 255, 255) : g.player.color;
    int px = WIN_W / 2 + static_cast<int>(g.steerVisual * 18.0f);
    drawCarSprite(hdc, px, WIN_H - 18, 126, 74, col, in.down);

    // Speed lines at high velocity
    if (g.player.speed > 170.0f && g.state == GameState::Playing) {
        HPEN pen = CreatePen(PS_SOLID, 2, RGB(220, 235, 255));
        HGDIOBJ oldPen = SelectObject(hdc, pen);
        for (int i = 0; i < 6; ++i) {
            int lx = (i < 3) ? (60 + i * 70) : (WIN_W - 60 - (i - 3) * 70);
            int ly = HORIZON_Y + 60 + (static_cast<int>(g.uiTime * 600.0f) + i * 95) % 300;
            MoveToEx(hdc, lx, ly, nullptr);
            LineTo(hdc, lx + (i < 3 ? -18 : 18), ly + 38);
        }
        SelectObject(hdc, oldPen);
        DeleteObject(pen);
    }
}

void renderHUD(HDC hdc, const Game& g) {
    fillRect(hdc, 0, 0, WIN_W, 44, RGB(15, 18, 28));
    fillRect(hdc, 0, 44, WIN_W, 2, RGB(0, 180, 255));

    char hud[160];
    std::snprintf(hud, sizeof(hud),
                  "SPEED: %3d km/h    |    DIST: %5d m    |    SCORE: %6d    |    BEST: %6d    |    LIVES: %d    |    LVL: %d",
                  static_cast<int>(g.player.speed),
                  static_cast<int>(g.distance),
                  g.score,
                  g.bestScore,
                  g.lives,
                  g.difficultyLevel);
    drawTextCentered(hdc, WIN_W / 2, 11, hud, RGB(240, 245, 255), 20, true);
}

void renderOverlay(HDC hdc, const Game& g) {
    if (g.state == GameState::Title) {
        fillRect(hdc, WIN_W / 2 - 260, 175, 520, 260, RGB(16, 20, 34));
        drawTextCentered(hdc, WIN_W / 2, 195, "OUTRUN 3D RACER", RGB(255, 200, 60), 38, true);
        drawTextCentered(hdc, WIN_W / 2, 260, "A / D or Left / Right : Steer", RGB(220, 230, 245), 20, false);
        drawTextCentered(hdc, WIN_W / 2, 290, "W / Up : Accelerate   |   S / Down : Brake", RGB(220, 230, 245), 20, false);
        drawTextCentered(hdc, WIN_W / 2, 320, "P : Pause   |   ESC : Quit", RGB(220, 230, 245), 20, false);
        if (static_cast<int>(g.uiTime * 2.5f) % 2 == 0) {
            drawTextCentered(hdc, WIN_W / 2, 375, "PRESS W / UP / R TO START", RGB(80, 245, 140), 24, true);
        }
    } else if (g.state == GameState::Paused) {
        fillRect(hdc, WIN_W / 2 - 180, 240, 360, 120, RGB(16, 20, 34));
        drawTextCentered(hdc, WIN_W / 2, 262, "PAUSED", RGB(255, 200, 60), 36, true);
        drawTextCentered(hdc, WIN_W / 2, 312, "Press P to Resume", RGB(220, 230, 245), 20, false);
    } else if (g.state == GameState::GameOver) {
        fillRect(hdc, WIN_W / 2 - 220, 200, 440, 210, RGB(28, 14, 20));
        drawTextCentered(hdc, WIN_W / 2, 220, "GAME OVER", RGB(255, 70, 80), 38, true);
        char buf[64];
        std::snprintf(buf, sizeof(buf), "FINAL SCORE: %d", g.score);
        drawTextCentered(hdc, WIN_W / 2, 280, buf, RGB(245, 245, 255), 24, true);
        drawTextCentered(hdc, WIN_W / 2, 330, "Press R to Restart  |  ESC to Quit", RGB(80, 245, 140), 20, false);
    }
}

void renderFrame(HDC windowDC, HDC memDC, uint32_t* pixels, const Game& g, const Input& in) {
    renderSky(memDC, pixels, g);
    renderRoadAndProps(memDC, pixels, g);
    renderTraffic(memDC, g);
    renderPlayer(memDC, g, in);
    renderHUD(memDC, g);
    renderOverlay(memDC, g);
    BitBlt(windowDC, 0, 0, WIN_W, WIN_H, memDC, 0, 0, SRCCOPY);
}

// ============================================================================
// Win32 Window & Game Loop
// ============================================================================
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int nCmdShow) {
    WNDCLASSA wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = "OutRunRacerWnd";
    RegisterClassA(&wc);

    RECT wr = {0, 0, WIN_W, WIN_H};
    AdjustWindowRect(&wr, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);

    HWND hwnd = CreateWindowA("OutRunRacerWnd", "OutRun 3D Racer",
                              WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                              CW_USEDEFAULT, CW_USEDEFAULT,
                              wr.right - wr.left, wr.bottom - wr.top,
                              nullptr, nullptr, hInst, nullptr);
    if (!hwnd) return 1;
    ShowWindow(hwnd, nCmdShow);

    HDC windowDC = GetDC(hwnd);
    HDC memDC = CreateCompatibleDC(windowDC);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = WIN_W;
    bmi.bmiHeader.biHeight = -WIN_H; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    uint32_t* pixels = nullptr;
    HBITMAP memBmp = CreateDIBSection(windowDC, &bmi, DIB_RGB_COLORS, reinterpret_cast<void**>(&pixels), nullptr, 0);
    HBITMAP oldBmp = static_cast<HBITMAP>(SelectObject(memDC, memBmp));

    Game game;
    generateTrack(game.track);
    game.bestScore = loadBestScore();
    resetGame(game);

    using clock = std::chrono::steady_clock;
    auto prevTime = clock::now();
    float accumulator = 0.0f;

    MSG msg{};
    bool running = true;
    while (running) {
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) running = false;
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        if (!running) break;

        auto now = clock::now();
        float frameDt = std::chrono::duration<float>(now - prevTime).count();
        prevTime = now;
        if (frameDt > 0.1f) frameDt = 0.1f;
        accumulator += frameDt;

        Input in = pollInput(game);
        if (in.escPressed) break;

        while (accumulator >= FIXED_DT) {
            updateGame(game, in, FIXED_DT);
            accumulator -= FIXED_DT;
        }

        renderFrame(windowDC, memDC, pixels, game, in);

        auto afterRender = clock::now();
        float elapsed = std::chrono::duration<float>(afterRender - now).count();
        if (elapsed < FIXED_DT) {
            DWORD sleepMs = static_cast<DWORD>((FIXED_DT - elapsed) * 1000.0f);
            if (sleepMs > 0) Sleep(sleepMs);
        }
    }

    if (game.score > game.bestScore) saveBestScore(game.score);

    SelectObject(memDC, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDC);
    ReleaseDC(hwnd, windowDC);
    return 0;
}
