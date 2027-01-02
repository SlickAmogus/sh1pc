// SPDX-License-Identifier: GPL-3.0-or-later
//
// map_editor_qt.cpp - Qt 6 Widgets front-end for the standalone map editor.
//
// The editor core (EditorState, disc/LM/TIM loaders, mod JSON, MCP server and
// the legacy-OpenGL scene renderer) lives in map_editor_pc.cpp and is compiled
// into this translation unit with SH_QT_EDITOR defined, which leaves out the
// old SDL/ImGui window.

#define SDL_MAIN_HANDLED 1
#define SH_QT_EDITOR 1
#include "map_editor_pc.cpp"

#include <QApplication>
#include <QMainWindow>
#include <QOpenGLWidget>
#include <QDockWidget>
#include <QMenuBar>
#include <QToolBar>
#include <QStatusBar>
#include <QTreeWidget>
#include <QLineEdit>
#include <QComboBox>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QPlainTextEdit>
#include <QListWidget>
#include <QLabel>
#include <QPushButton>
#include <QToolButton>
#include <QScrollArea>
#include <QFormLayout>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QSplitter>
#include <QDialog>
#include <QMessageBox>
#include <QInputDialog>
#include <QFileDialog>
#include <QTimer>
#include <QSettings>
#include <QSurfaceFormat>
#include <QAction>
#include <QActionGroup>
#include <QMenu>
#include <QClipboard>
#include <QGuiApplication>
#include <QStyleFactory>
#include <QPainter>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QKeyEvent>
#include <QElapsedTimer>
#include <QShortcut>
#include <QKeySequence>
#include <QDesktopServices>
#include <QUrl>
#include <QDir>
#include <QFile>
#include <QHeaderView>
#include <QSignalBlocker>
#include <QPolygonF>
#include <QPen>
#include <QSet>
#include <QTextCursor>
#include <QFont>
#include <QFontMetrics>
#include <QCursor>
#include <QPixmap>
#include <QIcon>
#include <QStyle>

struct EditorApp;
static void App_RefreshAll(EditorApp* app);
static void App_ShowHelp(EditorApp* app);
static void App_RenameSelectedObject(EditorApp* app);
static void App_UpdateStatus(EditorApp* app);

// ---------------------------------------------------------------------------
// 3D viewport: renders the map/scene with the core's legacy-GL renderer and
// overlays selection, labels and the orientation gizmo with QPainter.
// ---------------------------------------------------------------------------
class ViewportWidget : public QOpenGLWidget {
public:
    EditorState* st = nullptr;
    EditorApp* app = nullptr;
    std::string pendingEventPreset;
    QSet<int> heldKeys;
    bool rightDown = false;
    QPointF lastMouse;
    std::function<void()> onFirstFrame;

    explicit ViewportWidget(QWidget* parent = nullptr) : QOpenGLWidget(parent) {
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
        setMinimumSize(160, 120);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    void tickCamera(float dt) {
        if (!st || !rightDown) return;
        float fwdX = -std::sin(st->camYaw) * std::cos(st->camPitch);
        float fwdY = std::sin(st->camPitch);
        float fwdZ = -std::cos(st->camYaw) * std::cos(st->camPitch);
        float rightX = std::cos(st->camYaw);
        float rightZ = -std::sin(st->camYaw);
        bool fast = heldKeys.contains(Qt::Key_Shift) || (QGuiApplication::keyboardModifiers() & Qt::ShiftModifier);
        float spd = st->camSpeed * dt * (fast ? 2.5f : 1.0f);
        if (heldKeys.contains(Qt::Key_W)) { st->camPos[0] += fwdX * spd; st->camPos[1] += fwdY * spd; st->camPos[2] += fwdZ * spd; }
        if (heldKeys.contains(Qt::Key_S)) { st->camPos[0] -= fwdX * spd; st->camPos[1] -= fwdY * spd; st->camPos[2] -= fwdZ * spd; }
        if (heldKeys.contains(Qt::Key_D)) { st->camPos[0] += rightX * spd; st->camPos[2] += rightZ * spd; }
        if (heldKeys.contains(Qt::Key_A)) { st->camPos[0] -= rightX * spd; st->camPos[2] -= rightZ * spd; }
        if (heldKeys.contains(Qt::Key_E)) { st->camPos[1] += spd; }
        if (heldKeys.contains(Qt::Key_Q)) { st->camPos[1] -= spd; }
    }

protected:
    void paintGL() override {
        if (!st) return;
        if (onFirstFrame) { auto fn = onFirstFrame; onFirstFrame = nullptr; fn(); }
        float dpr = (float)devicePixelRatioF();
        int pw = (int)std::lround((float)width() * dpr);
        int ph = (int)std::lround((float)height() * dpr);
        if (pw <= 0 || ph <= 0) return;
        for (const auto& o : st->objects) {
            if ((o.kind == "model" || o.kind == "mesh") && !o.id.empty()) EnsureModelMeshCached(*st, o.id);
            if (o.kind == "pickup") {
                const char* pm = PickupWorldModelName(o.item);
                if (pm) EnsureModelMeshCached(*st, pm);
            }
        }
        Draw3DGridAndScene(*st, 0, 0, pw, ph);
        if (st->showCamPiP) {
            int pipW = std::max(160, pw / 4);
            int pipH = std::max(120, ph / 4);
            st->camPiPRect = UiRect((float)(pw - pipW - 12), 12.0f, (float)pipW, (float)pipH);
        } else {
            st->camPiPRect = UiRect();
        }
        DrawCamZonePiP(*st, pw, ph);
        drawOverlay();
        takeScreenshotIfRequested(pw, ph);
    }

    void drawOverlay() {
        int lw = width(), lh = height();
        if (lw <= 0 || lh <= 0) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        if (st->rectSelecting) {
            QRectF r(QPointF(std::min(st->rectStart[0], st->rectEnd[0]), std::min(st->rectStart[1], st->rectEnd[1])),
                     QPointF(std::max(st->rectStart[0], st->rectEnd[0]), std::max(st->rectStart[1], st->rectEnd[1])));
            p.fillRect(r, QColor(90, 160, 255, 40));
            p.setPen(QPen(QColor(120, 180, 255, 220), 1.0));
            p.drawRect(r);
        }
        if (st->snapMarkerValid) {
            float sx, sy;
            if (ProjectWorldToScreen(*st, st->snapMarker[0], st->snapMarker[1], st->snapMarker[2], lw, lh, sx, sy)) {
                p.setPen(QPen(QColor(255, 220, 65), 2.0));
                p.drawEllipse(QPointF(sx, sy), 7.0, 7.0);
                p.drawLine(QPointF(sx - 10, sy), QPointF(sx + 10, sy));
                p.drawLine(QPointF(sx, sy - 10), QPointF(sx, sy + 10));
            }
        }
        if (st->hasCursor) {
            float sx, sy;
            if (ProjectWorldToScreen(*st, st->cursorPos[0], st->cursorPos[1], st->cursorPos[2], lw, lh, sx, sy)) {
                p.setPen(QPen(QColor(255, 80, 80), 1.5));
                p.drawEllipse(QPointF(sx, sy), 6.0, 6.0);
                p.drawLine(QPointF(sx - 9, sy), QPointF(sx + 9, sy));
                p.drawLine(QPointF(sx, sy - 9), QPointF(sx, sy + 9));
            }
        }
        if (st->groundProbe) {
            QPointF mp = mapFromGlobal(QCursor::pos());
            float gp[3];
            if (MouseToGround(*st, (float)mp.x(), (float)mp.y(), lw, lh, gp)) {
                float gy;
                if (RaycastDownToMesh(*st, gp[0], gp[2], st->camPos[1], gy)) {
                    float sx, sy;
                    if (ProjectWorldToScreen(*st, gp[0], gy, gp[2], lw, lh, sx, sy)) {
                        p.setPen(Qt::NoPen);
                        p.setBrush(QColor(120, 255, 160));
                        p.drawEllipse(QPointF(sx, sy), 4.0, 4.0);
                        p.setPen(QColor(160, 255, 190));
                        p.drawText(QPointF(sx + 8, sy - 8), QString("ground y=%1").arg(gy, 0, 'f', 2));
                    }
                }
            }
        }
        QFontMetrics fm(p.font());
        for (int i = 0; i < (int)st->objects.size(); ++i) {
            const auto& obj = st->objects[i];
            if (!obj.visible) continue;
            float sx, sy;
            if (!ProjectWorldToScreen(*st, obj.pos[0], obj.pos[1] + 0.6f, obj.pos[2], lw, lh, sx, sy)) continue;
            QColor col(230, 230, 240);
            if (obj.kind == "event") col = QColor(195, 130, 255);
            else if (obj.kind == "door") col = QColor(255, 165, 55);
            else if (obj.kind == "camera") col = QColor(90, 175, 255);
            else if (obj.kind == "floor") col = QColor(75, 225, 110);
            else if (obj.kind == "wall") col = QColor(255, 130, 45);
            QString lbl = QString::fromStdString(obj.id + " [" + obj.kind + "]");
            int tw = fm.horizontalAdvance(lbl);
            int th = fm.height();
            QRectF box(sx - 8, sy - th - 5, tw + 16, th + 8);
            p.setPen(QPen(QColor(col.red(), col.green(), col.blue(), 150), 1.2));
            p.setBrush(QColor(18, 22, 28, 215));
            p.drawRoundedRect(box, 5, 5);
            p.setPen(col);
            p.drawText(QPointF(sx, sy - 1), lbl);
        }
        {
            auto drawTag = [&](float wx, float wy, float wz, const QString& txt, QColor col, bool force, std::vector<QPointF>& placed) {
                float dx = wx - st->camPos[0], dy = wy - st->camPos[1], dz = wz - st->camPos[2];
                if (!force && (dx * dx + dy * dy + dz * dz) > 28.0f * 28.0f) return;
                float sx, sy;
                if (!ProjectWorldToScreen(*st, wx, wy, wz, lw, lh, sx, sy)) return;
                if (sx < 60 || sy < 56 || sx > (float)lw - 60 || sy > (float)lh - 40) return;
                if (!force) {
                    for (const auto& pt : placed) {
                        if (std::fabs((float)pt.x() - sx) < 90.0f && std::fabs((float)pt.y() - sy) < 15.0f) return;
                    }
                }
                placed.push_back(QPointF(sx, sy));
                int tw = fm.horizontalAdvance(txt);
                int th = fm.height();
                QRectF box(sx - 7, sy - 3, tw + 14, th + 6);
                p.setPen(QPen(QColor(col.red(), col.green(), col.blue(), 125), 1.0));
                p.setBrush(QColor(16, 19, 25, 210));
                p.drawRoundedRect(box, 4, 4);
                p.setPen(col);
                p.drawText(QPointF(sx, sy + fm.ascent()), txt);
            };
            std::vector<QPointF> placed;
            for (int ei = 0; ei < (int)st->mapEvents.size(); ++ei) {
                const auto& ev = st->mapEvents[ei];
                if (!ev.hasPos) continue;
                bool isDoor = (ev.kind == "door");
                if (isDoor && !st->showDoors) continue;
                if (!isDoor && !st->showEvents) continue;
                QColor col;
                if (ei == st->selectedEventIdx) col = QColor(255, 255, 255);
                else if (isDoor) col = QColor(255, 140, 26);
                else if (ev.kind == "item") col = QColor(255, 217, 51);
                else if (ev.handler.find("Cutscene") != std::string::npos) col = QColor(255, 102, 230);
                else if (ev.kind == "message") col = QColor(102, 230, 255);
                else if (ev.kind == "fmv") col = QColor(255, 128, 128);
                else if (ev.sysState.find("EventSetFlag") != std::string::npos) col = QColor(153, 255, 153);
                else if (ev.sysState.find("PlaySound") != std::string::npos) col = QColor(128, 179, 255);
                else if (!ev.handler.empty()) col = QColor(179, 128, 255);
                else col = QColor(217, 217, 217);
                drawTag(ev.x, ev.y + 1.35f, ev.z, QString::fromStdString(ev.label), col, ei == st->selectedEventIdx, placed);
            }
            if (st->showMapPoints) {
                for (int pi = 0; pi < (int)st->mapPoints.size(); ++pi) {
                    const auto& mp = st->mapPoints[pi];
                    QString tag = QString("point %1").arg(mp.idx);
                    for (const auto& ev : st->mapEvents) {
                        if (ev.poi == mp.idx && !ev.label.empty()) {
                            tag = QString("pt %1 · %2").arg(mp.idx).arg(QString::fromStdString(ev.label));
                            break;
                        }
                    }
                    drawTag(mp.x, 0.3f, mp.z, tag, QColor(140, 217, 255), pi == st->selectedPointIdx, placed);
                }
            }
            if (st->showSpawns) {
                for (int si = 0; si < (int)st->mapSpawns.size(); ++si) {
                    const auto& sp = st->mapSpawns[si];
                    QString lbl = QString("%1 [%2:%3] %4").arg(QString::fromStdString(sp.chara)).arg(sp.group).arg(sp.slot).arg(QString::fromStdString(sp.difficulty));
                    drawTag(sp.x, 1.75f, sp.z, lbl, QColor(255, 130, 200), si == st->selectedSpawnIdx, placed);
                }
            }
            if (st->selectedWorldIdx >= 0 && st->selectedWorldIdx < (int)st->worldInstances.size()) {
                const auto& wi = st->worldInstances[st->selectedWorldIdx];
                drawTag((wi.minB[0] + wi.maxB[0]) * 0.5f, wi.maxB[1] + 0.3f, (wi.minB[2] + wi.maxB[2]) * 0.5f,
                        QString::fromStdString(wi.name), QColor(170, 235, 255), true, placed);
            }
        }
        {
            float axCx = (float)lw - 86.0f;
            float axCy = 74.0f;
            float axR = 26.0f;
            auto drawAxisDot = [&](float vx, float vy, float vz, QColor c, const char* name) {
                float cy = std::cos(st->camYaw), sy = std::sin(st->camYaw);
                float cp = std::cos(st->camPitch), sp = std::sin(st->camPitch);
                float rx = vx * cy - vz * sy;
                float rz = vx * sy + vz * cy;
                float ry = vy * cp + rz * sp;
                QPointF pt(axCx + rx * axR, axCy - ry * axR);
                p.setPen(QPen(c, 2.0));
                p.drawLine(QPointF(axCx, axCy), pt);
                p.setPen(Qt::NoPen);
                p.setBrush(c);
                p.drawEllipse(pt, 8.0, 8.0);
                p.setPen(QColor(15, 15, 15));
                p.drawText(QRectF(pt.x() - 6, pt.y() - 8, 12, 16), Qt::AlignCenter, name);
            };
            drawAxisDot(1, 0, 0, QColor(235, 75, 75), "X");
            drawAxisDot(0, 1, 0, QColor(95, 220, 95), "Y");
            drawAxisDot(0, 0, 1, QColor(80, 145, 255), "Z");
            p.setPen(QColor(210, 215, 225));
            p.drawText(QRectF(axCx - 24, axCy + axR + 4, 48, 16), Qt::AlignCenter, "Persp");
        }
        p.end();
    }

    void takeScreenshotIfRequested(int pw, int ph) {
        if (st->screenshotPath[0] == '\0') return;
        std::vector<u8> px((size_t)pw * (size_t)ph * 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, pw, ph, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        std::vector<u32> rgba((size_t)pw * (size_t)ph);
        for (int y = 0; y < ph; ++y) {
            const u8* row = px.data() + (size_t)(ph - 1 - y) * (size_t)pw * 4;
            for (int x = 0; x < pw; ++x) {
                rgba[(size_t)y * (size_t)pw + (size_t)x] = (u32)row[x * 4 + 0] |
                    ((u32)row[x * 4 + 1] << 8) | ((u32)row[x * 4 + 2] << 16) | ((u32)row[x * 4 + 3] << 24);
            }
        }
        std::error_code sec;
        fs::create_directories(fs::path(st->screenshotPath).parent_path(), sec);
        WriteTgaRGBA(st->screenshotPath, pw, ph, rgba);
        ConsolePrint(*st, std::string("screenshot: ") + st->screenshotPath);
        st->screenshotPath[0] = '\0';
    }

    void mousePressEvent(QMouseEvent* e) override {
        if (!st) return;
        setFocus();
        int winW = width(), winH = height();
        float mx = (float)e->position().x(), my = (float)e->position().y();
        bool addSel = (e->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier)) != 0;
        if (e->button() == Qt::LeftButton) {
            if (st->tool == ToolKind::ColFloor || st->tool == ToolKind::ColWall) {
                float gp[3];
                if (MouseToGround(*st, mx, my, winW, winH, gp)) {
                    st->toolPoints.push_back({gp[0], gp[1], gp[2]});
                    if (st->toolPoints.size() >= 2) {
                        const auto& p0 = st->toolPoints[0];
                        const auto& p1 = st->toolPoints[1];
                        PushUndo(*st);
                        EditorObject o;
                        bool isFloor = (st->tool == ToolKind::ColFloor);
                        const char* prefix = isFloor ? "floor_" : "wall_";
                        int nextNum = 1;
                        for (bool clash = true; clash; ++nextNum) {
                            std::string cand = std::string(prefix) + std::to_string(nextNum);
                            clash = false;
                            for (const auto& existing : st->objects) {
                                if (existing.id == cand) { clash = true; break; }
                            }
                            if (!clash) { o.id = cand; break; }
                        }
                        o.kind = isFloor ? "floor" : "wall";
                        o.pos[0] = (p0[0] + p1[0]) * 0.5f;
                        o.pos[1] = isFloor ? -0.1f : 0.0f;
                        o.pos[2] = (p0[2] + p1[2]) * 0.5f;
                        o.scale[0] = std::max(0.2f, std::fabs(p1[0] - p0[0]));
                        o.scale[1] = isFloor ? 0.1f : 2.5f;
                        o.scale[2] = std::max(0.2f, std::fabs(p1[2] - p0[2]));
                        st->objects.push_back(o);
                        st->selectedIdx = (int)st->objects.size() - 1;
                        st->unsaved = true;
                        std::snprintf(st->statusMsg, sizeof(st->statusMsg), "Created %s", o.kind.c_str());
                        st->toolPoints.clear();
                        st->tool = ToolKind::None;
                    } else {
                        std::snprintf(st->statusMsg, sizeof(st->statusMsg), "%s: click the opposite corner",
                                      st->tool == ToolKind::ColFloor ? "Collision floor" : "Collision wall");
                    }
                    if (app) App_RefreshAll(app);
                    return;
                }
            } else if (st->tool == ToolKind::Event) {
                float gp[3];
                if (MouseToGround(*st, mx, my, winW, winH, gp)) {
                    PushUndo(*st);
                    EditorObject o;
                    const std::string& preset = pendingEventPreset;
                    const char* base = preset.empty() ? "event" : preset.c_str();
                    int nextNum = 1;
                    for (bool clash = true; clash; ++nextNum) {
                        std::string cand = std::string(base) + "_" + std::to_string(nextNum);
                        clash = false;
                        for (const auto& existing : st->objects) {
                            if (existing.id == cand) { clash = true; break; }
                        }
                        if (!clash) { o.id = cand; break; }
                    }
                    o.kind = "event";
                    o.pos[0] = gp[0]; o.pos[1] = 0.0f; o.pos[2] = gp[2];
                    o.scale[0] = 1.0f; o.scale[1] = 1.0f; o.scale[2] = 1.0f;
                    o.roomIdx = (st->activeRoomFilter >= 0) ? st->activeRoomFilter : 0;
                    if (preset == "door_jammed") {
                        o.activation = "action";
                        o.text = "It's jammed. The door won't open.";
                    } else if (preset == "door_locked") {
                        o.activation = "action";
                        o.text = "The door is locked.";
                    } else if (preset == "door_unlocked") {
                        o.activation = "action";
                        o.text = "Unlocked.";
                    } else if (preset == "elevator") {
                        o.activation = "action";
                        o.text = "Press the elevator button?";
                    } else if (preset == "stairs" || preset == "gate") {
                        o.activation = "action";
                    } else if (preset == "save_pad") {
                        o.activation = "action";
                        o.text = "Save your progress?";
                    } else if (preset == "map_pickup") {
                        o.activation = "action";
                        o.text = "Picked up the map.";
                    } else if (preset == "item_pickup") {
                        o.activation = "action";
                        o.text = "Picked up an item.";
                    } else if (preset == "message") {
                        o.activation = "action";
                        o.text = "Nothing unusual here.";
                    } else if (preset == "note_memo") {
                        o.activation = "action";
                        o.text = "There's a memo written here.";
                    } else if (preset == "picture_sign") {
                        o.activation = "action";
                        o.text = "It's a picture on the wall.";
                    } else if (preset == "cutscene" || preset == "boss_event" || preset == "npc_event") {
                        o.activation = "enter";
                        o.once = true;
                    } else if (preset == "sfx_trigger" || preset == "music_ambience" || preset == "alarm_bell") {
                        o.activation = "enter";
                    } else if (preset == "switch_lever" || preset == "puzzle_trigger") {
                        o.activation = "action";
                        o.text = "Use the switch?";
                    } else if (!preset.empty() && preset != "custom") {
                        bool isEnter = (preset.find("Cutscene") != std::string::npos ||
                                        preset.find("Boss") != std::string::npos);
                        o.activation = isEnter ? "enter" : "action";
                        o.once = isEnter;
                        o.text = preset;
                    }
                    st->objects.push_back(o);
                    st->selectedIdx = (int)st->objects.size() - 1;
                    st->multiSelected.clear();
                    st->unsaved = true;
                    st->tool = ToolKind::None;
                    pendingEventPreset.clear();
                    std::snprintf(st->statusMsg, sizeof(st->statusMsg), "Placed %s", o.id.c_str());
                    if (app) App_RefreshAll(app);
                    return;
                }
            }
            int axis = PickGizmoAxis(*st, mx, my, winW, winH);
            if (axis >= 0 && st->selectedWorldIdx >= 0 && st->selectedWorldIdx < (int)st->worldInstances.size()) {
                PushUndo(*st);
                st->activeGizmoAxis = axis;
                st->dragStartMouse[0] = mx; st->dragStartMouse[1] = my;
                const auto& wi = st->worldInstances[st->selectedWorldIdx];
                st->dragStartPos[0] = wi.pos[0]; st->dragStartPos[1] = wi.pos[1]; st->dragStartPos[2] = wi.pos[2];
            } else if (axis >= 0 && st->selectedIdx >= 0 && st->selectedIdx < (int)st->objects.size()) {
                PushUndo(*st);
                st->activeGizmoAxis = axis;
                st->dragStartMouse[0] = mx; st->dragStartMouse[1] = my;
                auto& selO = st->objects[st->selectedIdx];
                const float* srcArr = (st->gizmo == GizmoMode::Rotate) ? selO.rot :
                                      (st->gizmo == GizmoMode::Scale)  ? selO.scale : selO.pos;
                st->dragStartPos[0] = srcArr[0]; st->dragStartPos[1] = srcArr[1]; st->dragStartPos[2] = srcArr[2];
                st->dragIndices.clear();
                st->dragStartMulti.clear();
                st->dragIndices.push_back(st->selectedIdx);
                for (int idx : st->multiSelected) {
                    if (idx != st->selectedIdx && idx >= 0 && idx < (int)st->objects.size())
                        st->dragIndices.push_back(idx);
                }
                for (int idx : st->dragIndices) {
                    const auto& po = st->objects[idx].pos;
                    st->dragStartMulti.push_back({po[0], po[1], po[2]});
                }
                st->snapCandidates.clear();
                if (st->gizmo == GizmoMode::Move) {
                    for (const auto& mv : st->loadedMeshVerts) {
                        float sdx = mv.x - selO.pos[0], sdy = mv.y - selO.pos[1], sdz = mv.z - selO.pos[2];
                        if (sdx * sdx + sdy * sdy + sdz * sdz <= 25.0f * 25.0f)
                            st->snapCandidates.push_back({mv.x, mv.y, mv.z});
                    }
                    for (int oi = 0; oi < (int)st->objects.size(); ++oi) {
                        if (std::find(st->dragIndices.begin(), st->dragIndices.end(), oi) != st->dragIndices.end()) continue;
                        st->snapCandidates.push_back({st->objects[oi].pos[0], st->objects[oi].pos[1], st->objects[oi].pos[2]});
                    }
                }
            } else {
                if (st->part == PartMode::Points && !st->loadedMeshVerts.empty()) {
                    int bestV = -1;
                    float bestD = 18.0f;
                    for (int vi = 0; vi < (int)st->loadedMeshVerts.size(); ++vi) {
                        float sx, sy;
                        const auto& mv = st->loadedMeshVerts[vi];
                        if (!ProjectWorldToScreen(*st, mv.x, mv.y, mv.z, winW, winH, sx, sy)) continue;
                        float d = std::hypot(mx - sx, my - sy);
                        if (d < bestD) { bestD = d; bestV = vi; }
                    }
                    st->selectedVertIdx = bestV;
                    if (bestV >= 0) std::snprintf(st->statusMsg, sizeof(st->statusMsg), "Selected vertex #%d", bestV);
                } else if (st->part == PartMode::Faces && !st->loadedMeshTris.empty()) {
                    int bestT = -1;
                    float bestD = 24.0f;
                    for (int ti = 0; ti < (int)st->loadedMeshTris.size(); ++ti) {
                        const auto& tr = st->loadedMeshTris[ti];
                        const auto& a = st->loadedMeshVerts[tr.i0];
                        const auto& b = st->loadedMeshVerts[tr.i1];
                        const auto& c = st->loadedMeshVerts[tr.i2];
                        float cx = (a.x + b.x + c.x) / 3.0f;
                        float cy = (a.y + b.y + c.y) / 3.0f;
                        float cz = (a.z + b.z + c.z) / 3.0f;
                        float sx, sy;
                        if (!ProjectWorldToScreen(*st, cx, cy, cz, winW, winH, sx, sy)) continue;
                        float d = std::hypot(mx - sx, my - sy);
                        if (d < bestD) { bestD = d; bestT = ti; }
                    }
                    st->selectedTriIdx = bestT;
                    if (bestT >= 0) {
                        if (addSel) {
                            auto it = std::find(st->selectedFaces.begin(), st->selectedFaces.end(), bestT);
                            if (it != st->selectedFaces.end()) st->selectedFaces.erase(it);
                            else st->selectedFaces.push_back(bestT);
                            st->selectedTriIdx = bestT;
                        } else {
                            st->selectedFaces.clear();
                            st->selectedFaces.push_back(bestT);
                        }
                        std::snprintf(st->statusMsg, sizeof(st->statusMsg), "Selected face #%d (%zu selected)", bestT, st->selectedFaces.size());
                    } else {
                        st->selectedFaces.clear();
                    }
                } else {
                    int hit = PickObjectAtScreen(*st, mx, my, winW, winH);
                    if (hit < 0) {
                        st->rectSelecting = true;
                        st->rectStart[0] = mx; st->rectStart[1] = my;
                        st->rectEnd[0] = mx; st->rectEnd[1] = my;
                    }
                    st->selectedIdx = hit;
                    if (hit >= 0) {
                        st->selectedWorldIdx = -1; st->selectedEventIdx = -1; st->selectedSpawnIdx = -1;
                        if (addSel) {
                            auto it = std::find(st->multiSelected.begin(), st->multiSelected.end(), hit);
                            if (it != st->multiSelected.end()) st->multiSelected.erase(it);
                            else st->multiSelected.push_back(hit);
                            st->selectedIdx = hit;
                        } else {
                            st->multiSelected.clear();
                            st->selectedIdx = hit;
                        }
                        std::snprintf(st->statusMsg, sizeof(st->statusMsg), "Selected: %s [%s]",
                                      st->objects[hit].id.c_str(), st->objects[hit].kind.c_str());
                    } else {
                        MapMarkerPick mk = PickMapMarkerAtScreen(*st, mx, my, winW, winH);
                        int bestEv = (mk.type == 0) ? mk.index : -1;
                        int bestSp = (mk.type == 1) ? mk.index : -1;
                        if (mk.type == 2) {
                            st->selectedPointIdx = mk.index;
                            st->selectedIdx = st->selectedWorldIdx = st->selectedEventIdx = st->selectedSpawnIdx = -1;
                            std::snprintf(st->statusMsg, sizeof(st->statusMsg), "Selected point %d", mk.index);
                        } else if (bestEv >= 0) {
                            st->selectedEventIdx = bestEv; st->selectedSpawnIdx = -1; st->selectedWorldIdx = -1; st->selectedPointIdx = -1;
                            std::snprintf(st->statusMsg, sizeof(st->statusMsg), "Selected event: %s", st->mapEvents[bestEv].label.c_str());
                        } else if (bestSp >= 0) {
                            st->selectedSpawnIdx = bestSp; st->selectedEventIdx = -1; st->selectedWorldIdx = -1; st->selectedPointIdx = -1;
                            std::snprintf(st->statusMsg, sizeof(st->statusMsg), "Selected spawn: %s [%d:%d]",
                                          st->mapSpawns[bestSp].chara.c_str(), st->mapSpawns[bestSp].group, st->mapSpawns[bestSp].slot);
                        } else {
                            int bestW = -1; float bestWD = 42.0f;
                            for (int wi = 0; wi < (int)st->worldInstances.size(); ++wi) {
                                const auto& inst = st->worldInstances[wi];
                                float cx = (inst.minB[0] + inst.maxB[0]) * 0.5f;
                                float cy = (inst.minB[1] + inst.maxB[1]) * 0.5f;
                                float cz = (inst.minB[2] + inst.maxB[2]) * 0.5f;
                                float sx, sy;
                                if (!ProjectWorldToScreen(*st, cx, cy, cz, winW, winH, sx, sy)) continue;
                                float d = std::hypot(mx - sx, my - sy);
                                if (d < bestWD) { bestWD = d; bestW = wi; }
                            }
                            st->selectedWorldIdx = bestW;
                            st->selectedEventIdx = -1; st->selectedSpawnIdx = -1;
                            if (bestW >= 0) {
                                std::snprintf(st->statusMsg, sizeof(st->statusMsg), "Selected world object: %s",
                                              st->worldInstances[bestW].name.c_str());
                            } else {
                                std::snprintf(st->statusMsg, sizeof(st->statusMsg), "Clicked empty space.");
                            }
                        }
                    }
                }
            }
            if (app) App_RefreshAll(app);
        } else if (e->button() == Qt::RightButton) {
            rightDown = true;
            lastMouse = e->position();
            grabMouse();
            if (e->modifiers() & Qt::ShiftModifier) {
                float ro[3], rd[3];
                ScreenRay(*st, mx, my, winW, winH, ro, rd);
                if (std::fabs(rd[1]) > 1e-5f) {
                    float t = -ro[1] / rd[1];
                    if (t > 0.0f) {
                        st->cursorPos[0] = ro[0] + rd[0] * t;
                        st->cursorPos[1] = 0.0f;
                        st->cursorPos[2] = ro[2] + rd[2] * t;
                        st->hasCursor = true;
                        std::snprintf(st->statusMsg, sizeof(st->statusMsg), "3D cursor at (%.2f, %.2f)", st->cursorPos[0], st->cursorPos[2]);
                    }
                }
            }
        }
        update();
    }

    void mouseMoveEvent(QMouseEvent* e) override {
        if (!st) return;
        int winW = width(), winH = height();
        float mx = (float)e->position().x(), my = (float)e->position().y();
        if (st->rectSelecting) {
            st->rectEnd[0] = mx; st->rectEnd[1] = my;
        }
        if (st->activeGizmoAxis >= 0 && st->selectedWorldIdx >= 0 && st->selectedWorldIdx < (int)st->worldInstances.size()) {
            auto& wi = st->worldInstances[st->selectedWorldIdx];
            int a = st->activeGizmoAxis;
            float dx = mx - st->dragStartMouse[0];
            float dy = my - st->dragStartMouse[1];
            float dist = std::hypot(st->dragStartPos[0] - st->camPos[0],
                                    st->dragStartPos[1] - st->camPos[1],
                                    st->dragStartPos[2] - st->camPos[2]);
            float sens = std::max(0.005f, dist * 0.002f);
            float delta = ProjectGizmoDragDelta(*st, a, st->dragStartPos, dx, dy, sens, winW, winH);
            float newVal = st->dragStartPos[a] + delta;
            if (st->snapGrid && st->snapStep > 0.0f) newVal = std::round(newVal / st->snapStep) * st->snapStep;
            float step = newVal - wi.pos[a];
            if (std::fabs(step) > 1e-5f) {
                wi.pos[a] = newVal;
                for (size_t vi = wi.vStart; vi < wi.vEnd && vi < st->loadedMeshVerts.size(); ++vi) {
                    if (a == 0) st->loadedMeshVerts[vi].x += step;
                    else if (a == 1) st->loadedMeshVerts[vi].y += step;
                    else st->loadedMeshVerts[vi].z += step;
                }
                wi.minB[a] += step; wi.maxB[a] += step;
                std::snprintf(st->statusMsg, sizeof(st->statusMsg), "Move %s %c: %.2f", wi.name.c_str(), "XYZ"[a], newVal);
            }
        } else if (st->activeGizmoAxis >= 0 && st->selectedIdx >= 0 && st->selectedIdx < (int)st->objects.size()) {
            auto& obj = st->objects[st->selectedIdx];
            int a = st->activeGizmoAxis;
            float dx = mx - st->dragStartMouse[0];
            float dy = my - st->dragStartMouse[1];
            float dist = std::hypot(st->dragStartPos[0] - st->camPos[0],
                                    st->dragStartPos[1] - st->camPos[1],
                                    st->dragStartPos[2] - st->camPos[2]);
            float sens = std::max(0.005f, dist * 0.002f);
            float delta = ProjectGizmoDragDelta(*st, a, st->dragStartPos, dx, dy, sens, winW, winH);
            if (st->gizmo == GizmoMode::Rotate) {
                float ang = st->dragStartPos[a] + (dx + dy) * 0.4f;
                if (st->snapGrid) ang = std::round(ang / 15.0f) * 15.0f;
                obj.rot[a] = ang;
                std::snprintf(st->statusMsg, sizeof(st->statusMsg), "Rotate %c: %.1f deg", "XYZ"[a], ang);
            } else if (st->gizmo == GizmoMode::Scale) {
                float sc = std::max(0.05f, st->dragStartPos[a] + delta);
                if (st->snapGrid) sc = std::max(0.05f, std::round(sc / 0.1f) * 0.1f);
                obj.scale[a] = sc;
                std::snprintf(st->statusMsg, sizeof(st->statusMsg), "Scale %c: %.2f", "XYZ"[a], sc);
            } else {
                float val = st->dragStartPos[a] + delta;
                if (st->snapGrid && st->snapStep > 0.0f) val = std::round(val / st->snapStep) * st->snapStep;
                st->snapMarkerValid = false;
                if (st->snapGeo) {
                    float snapPt[3];
                    if (FindSnapCandidate(*st, mx, my, winW, winH, snapPt)) {
                        val = snapPt[a];
                        st->snapMarker[0] = snapPt[0];
                        st->snapMarker[1] = snapPt[1];
                        st->snapMarker[2] = snapPt[2];
                        st->snapMarkerValid = true;
                    }
                }
                float step = val - st->dragStartPos[a];
                if (!st->dragIndices.empty() && st->dragStartMulti.size() == st->dragIndices.size()) {
                    for (size_t k = 0; k < st->dragIndices.size(); ++k) {
                        int idx = st->dragIndices[k];
                        if (idx >= 0 && idx < (int)st->objects.size())
                            st->objects[idx].pos[a] = st->dragStartMulti[k][a] + step;
                    }
                } else {
                    obj.pos[a] = val;
                }
                std::snprintf(st->statusMsg, sizeof(st->statusMsg), "Move %c: %.2f", "XYZ"[a], val);
            }
            st->unsaved = true;
        }
        if (rightDown) {
            float dx = (float)(e->position().x() - lastMouse.x());
            float dy = (float)(e->position().y() - lastMouse.y());
            st->camYaw -= dx * 0.004f;
            st->camPitch -= dy * 0.004f;
            if (st->camPitch > 1.5f) st->camPitch = 1.5f;
            if (st->camPitch < -1.5f) st->camPitch = -1.5f;
            lastMouse = e->position();
        }
        update();
    }

    void mouseReleaseEvent(QMouseEvent* e) override {
        if (!st) return;
        if (e->button() == Qt::LeftButton) {
            st->activeGizmoAxis = -1;
            st->snapCandidates.clear();
            st->snapMarkerValid = false;
            if (st->rectSelecting) {
                st->rectSelecting = false;
                int winW = width(), winH = height();
                float rx0 = std::min(st->rectStart[0], st->rectEnd[0]);
                float rx1 = std::max(st->rectStart[0], st->rectEnd[0]);
                float ry0 = std::min(st->rectStart[1], st->rectEnd[1]);
                float ry1 = std::max(st->rectStart[1], st->rectEnd[1]);
                if (rx1 - rx0 > 4.0f || ry1 - ry0 > 4.0f) {
                    bool add = (e->modifiers() & Qt::ShiftModifier) != 0;
                    if (!add) st->multiSelected.clear();
                    int count = 0;
                    for (int i = 0; i < (int)st->objects.size(); ++i) {
                        const auto& o = st->objects[i];
                        if (!o.visible) continue;
                        if (st->activeRoomFilter >= 0 && o.roomIdx != st->activeRoomFilter) continue;
                        float sx, sy;
                        if (!ProjectWorldToScreen(*st, o.pos[0], o.pos[1] + 0.5f, o.pos[2], winW, winH, sx, sy)) continue;
                        if (sx >= rx0 && sx <= rx1 && sy >= ry0 && sy <= ry1) {
                            if (std::find(st->multiSelected.begin(), st->multiSelected.end(), i) == st->multiSelected.end())
                                st->multiSelected.push_back(i);
                            st->selectedIdx = i;
                            count++;
                        }
                    }
                    std::snprintf(st->statusMsg, sizeof(st->statusMsg), "Selected %d object(s) in rectangle", count);
                }
            }
            if (app) App_RefreshAll(app);
        } else if (e->button() == Qt::RightButton) {
            rightDown = false;
            releaseMouse();
        }
        update();
    }

    void keyPressEvent(QKeyEvent* e) override {
        if (!st) { QOpenGLWidget::keyPressEvent(e); return; }
        if (e->isAutoRepeat()) return;
        heldKeys.insert(e->key());
        bool ctrl = (e->modifiers() & Qt::ControlModifier) != 0;
        bool shift = (e->modifiers() & Qt::ShiftModifier) != 0;
        bool handled = true;
        switch (e->key()) {
            case Qt::Key_S: if (ctrl) { SaveModObjects(*st); if (app) App_RefreshAll(app); } else handled = false; break;
            case Qt::Key_Z: if (ctrl) { DoUndo(*st); if (app) App_RefreshAll(app); } else handled = false; break;
            case Qt::Key_Y: if (ctrl) { DoRedo(*st); if (app) App_RefreshAll(app); } else handled = false; break;
            case Qt::Key_C: if (ctrl) { CopySelected(*st, false); if (app) App_UpdateStatus(app); } else handled = false; break;
            case Qt::Key_X: if (ctrl) { CopySelected(*st, true); if (app) App_RefreshAll(app); } else handled = false; break;
            case Qt::Key_V: if (ctrl) { PasteClipboard(*st); if (app) App_RefreshAll(app); } else handled = false; break;
            case Qt::Key_A:
                if (ctrl) {
                    st->multiSelected.clear();
                    for (int i = 0; i < (int)st->objects.size(); ++i) st->multiSelected.push_back(i);
                    st->selectedIdx = -1;
                    if (app) App_RefreshAll(app);
                } else handled = false;
                break;
            case Qt::Key_D:
                if (ctrl && st->selectedIdx >= 0 && st->selectedIdx < (int)st->objects.size()) {
                    PushUndo(*st);
                    EditorObject copy = st->objects[st->selectedIdx];
                    copy.id += "_copy";
                    copy.pos[0] += 1.0f;
                    st->objects.push_back(copy);
                    st->selectedIdx = (int)st->objects.size() - 1;
                    st->unsaved = true;
                    if (app) App_RefreshAll(app);
                } else handled = false;
                break;
            case Qt::Key_Delete:
                if (st->selectedIdx >= 0 && st->selectedIdx < (int)st->objects.size()) {
                    PushUndo(*st);
                    st->objects.erase(st->objects.begin() + st->selectedIdx);
                    st->selectedIdx = -1;
                    st->multiSelected.clear();
                    st->unsaved = true;
                    if (app) App_RefreshAll(app);
                } else handled = false;
                break;
            case Qt::Key_Escape:
                st->selectedIdx = -1;
                st->multiSelected.clear();
                st->selectedEventIdx = -1;
                st->selectedSpawnIdx = -1;
                st->selectedPointIdx = -1;
                st->selectedWorldIdx = -1;
                st->tool = ToolKind::None;
                st->toolPoints.clear();
                if (app) App_RefreshAll(app);
                break;
            case Qt::Key_M: {
                int axis = shift ? 2 : 0;
                float pivot = (st->mirrorAboutCursor && st->hasCursor) ? st->cursorPos[axis] : 0.0f;
                bool any = false;
                PushUndo(*st);
                auto mirrorOne = [&](int idx) {
                    if (idx < 0 || idx >= (int)st->objects.size()) return;
                    st->objects[idx].pos[axis] = 2.0f * pivot - st->objects[idx].pos[axis];
                    st->objects[idx].rot[1] = -st->objects[idx].rot[1];
                    any = true;
                };
                if (st->selectedIdx >= 0) mirrorOne(st->selectedIdx);
                for (int idx : st->multiSelected) {
                    if (idx != st->selectedIdx) mirrorOne(idx);
                }
                if (!any) st->undoStack.pop_back();
                else st->unsaved = true;
                if (app) App_RefreshAll(app);
                break;
            }
            case Qt::Key_F1: if (app) App_ShowHelp(app); break;
            case Qt::Key_F2: if (app) App_RenameSelectedObject(app); break;
            case Qt::Key_F:
                if (st->selectedIdx >= 0 && st->selectedIdx < (int)st->objects.size()) {
                    auto& o = st->objects[st->selectedIdx];
                    st->camPos[0] = o.pos[0];
                    st->camPos[1] = o.pos[1] + 3.0f;
                    st->camPos[2] = o.pos[2] + 6.0f;
                } else handled = false;
                break;
            case Qt::Key_Left:
            case Qt::Key_Right:
            case Qt::Key_Up:
            case Qt::Key_Down:
            case Qt::Key_PageUp:
            case Qt::Key_PageDown:
                if (st->selectedIdx >= 0 && st->selectedIdx < (int)st->objects.size()) {
                    auto& selObj = st->objects[st->selectedIdx];
                    float step = st->snapGrid ? st->snapStep : 0.1f;
                    PushUndo(*st);
                    if (e->key() == Qt::Key_Left) selObj.pos[0] -= step;
                    if (e->key() == Qt::Key_Right) selObj.pos[0] += step;
                    if (e->key() == Qt::Key_Up) selObj.pos[2] -= step;
                    if (e->key() == Qt::Key_Down) selObj.pos[2] += step;
                    if (e->key() == Qt::Key_PageUp) selObj.pos[1] += step;
                    if (e->key() == Qt::Key_PageDown) selObj.pos[1] -= step;
                    st->unsaved = true;
                    if (app) App_RefreshAll(app);
                } else handled = false;
                break;
            default: handled = false; break;
        }
        if (!handled) QOpenGLWidget::keyPressEvent(e);
    }

    void keyReleaseEvent(QKeyEvent* e) override {
        if (!e->isAutoRepeat()) heldKeys.remove(e->key());
        QOpenGLWidget::keyReleaseEvent(e);
    }

    void focusOutEvent(QFocusEvent* e) override {
        heldKeys.clear();
        rightDown = false;
        QOpenGLWidget::focusOutEvent(e);
    }
};

// ---------------------------------------------------------------------------
// Model viewer viewport (DrawModelViewer3D).
// ---------------------------------------------------------------------------
class ModelViewerWidget : public QOpenGLWidget {
public:
    EditorState* st = nullptr;
    bool dragging = false;
    QPointF lastPos;
    explicit ModelViewerWidget(QWidget* parent = nullptr) : QOpenGLWidget(parent) {
        setMinimumHeight(40);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setFocusPolicy(Qt::ClickFocus);
    }
    QSize sizeHint() const override { return QSize(640, 260); }
protected:
    void paintGL() override {
        if (!st) return;
        float dpr = (float)devicePixelRatioF();
        int pw = (int)std::lround((float)width() * dpr);
        int ph = (int)std::lround((float)height() * dpr);
        if (pw <= 0 || ph <= 0) return;
        st->mvRect = UiRect(0, 0, (float)pw, (float)ph);
        DrawModelViewer3D(*st, pw, ph);
        st->mvRect = UiRect();
    }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton) { dragging = true; lastPos = e->position(); }
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (dragging && st) {
            QPointF d = e->position() - lastPos;
            lastPos = e->position();
            st->mvYaw += (float)d.x() * 0.01f;
            st->mvPitch += (float)d.y() * 0.01f;
            update();
        }
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton) dragging = false;
    }
};

// ---------------------------------------------------------------------------
// 2D UV preview canvas.
// ---------------------------------------------------------------------------
class UvPreview : public QWidget {
public:
    EditorState* st = nullptr;
    std::function<void()> onChanged;
    int dragCorner = -1;
    explicit UvPreview(QWidget* parent = nullptr) : QWidget(parent) { setMinimumSize(200, 200); }
    QPointF uvToPx(float u, float v) const {
        int sz = std::min(width(), height()) - 16;
        float ox = (width() - sz) * 0.5f, oy = (height() - sz) * 0.5f;
        return QPointF(ox + u * sz, oy + v * sz);
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), QColor(20, 24, 33));
        int sz = std::min(width(), height()) - 16;
        float ox = (width() - sz) * 0.5f, oy = (height() - sz) * 0.5f;
        p.fillRect(QRectF(ox, oy, sz, sz), QColor(28, 30, 36));
        p.setPen(QColor(110, 120, 140));
        p.drawRect(QRectF(ox, oy, sz, sz));
        if (!st || st->selectedTriIdx < 0 || st->selectedTriIdx >= (int)st->loadedMeshTris.size()) {
            p.setPen(QColor(130, 140, 155));
            p.drawText(rect(), Qt::AlignCenter, "Select a face (Fac mode)");
            return;
        }
        const auto& tri = st->loadedMeshTris[st->selectedTriIdx];
        QPolygonF poly;
        poly << uvToPx(tri.u0, tri.v0) << uvToPx(tri.u1, tri.v1) << uvToPx(tri.u2, tri.v2);
        p.setPen(QPen(QColor(255, 220, 65), 2));
        p.setBrush(QColor(255, 220, 65, 40));
        p.drawPolygon(poly);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(65, 195, 255));
        for (const auto& pt : poly) p.drawEllipse(pt, 5, 5);
    }
    void mousePressEvent(QMouseEvent* e) override {
        if (!st || st->selectedTriIdx < 0 || st->selectedTriIdx >= (int)st->loadedMeshTris.size()) return;
        const auto& tri = st->loadedMeshTris[st->selectedTriIdx];
        QPointF pts[3] = { uvToPx(tri.u0, tri.v0), uvToPx(tri.u1, tri.v1), uvToPx(tri.u2, tri.v2) };
        int best = 0; double bestD = 1e18;
        for (int k = 0; k < 3; ++k) {
            double dx = pts[k].x() - e->position().x(), dy = pts[k].y() - e->position().y();
            double d = dx * dx + dy * dy;
            if (d < bestD) { bestD = d; best = k; }
        }
        dragCorner = best;
        PushUndo(*st);
        applyPos(e->position());
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (dragCorner >= 0) applyPos(e->position());
    }
    void mouseReleaseEvent(QMouseEvent*) override { dragCorner = -1; }
    void applyPos(QPointF pos) {
        if (!st || st->selectedTriIdx < 0 || st->selectedTriIdx >= (int)st->loadedMeshTris.size() || dragCorner < 0) return;
        int sz = std::min(width(), height()) - 16;
        float ox = (width() - sz) * 0.5f, oy = (height() - sz) * 0.5f;
        float u = std::clamp((float)(pos.x() - ox) / (float)sz, 0.0f, 1.0f);
        float v = std::clamp((float)(pos.y() - oy) / (float)sz, 0.0f, 1.0f);
        auto& tri = st->loadedMeshTris[st->selectedTriIdx];
        if (dragCorner == 0) { tri.u0 = u; tri.v0 = v; }
        else if (dragCorner == 1) { tri.u1 = u; tri.v1 = v; }
        else { tri.u2 = u; tri.v2 = v; }
        st->unsaved = true;
        if (onChanged) onChanged();
        update();
    }
};

// ---------------------------------------------------------------------------
// Application shell: main window, docks and panels.
// ---------------------------------------------------------------------------
static QDoubleSpinBox* makeSpin(QWidget* parent, double val, double step, double lo = -100000.0, double hi = 100000.0) {
    auto* sb = new QDoubleSpinBox(parent);
    sb->setRange(lo, hi);
    sb->setDecimals(3);
    sb->setSingleStep(step);
    sb->setValue(val);
    sb->setKeyboardTracking(false);
    sb->setMinimumWidth(64);
    return sb;
}

static QWidget* makeVec3Row(QWidget* parent, QDoubleSpinBox*& x, QDoubleSpinBox*& y, QDoubleSpinBox*& z, const float v[3], double step) {
    auto* w = new QWidget(parent);
    auto* h = new QHBoxLayout(w);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(4);
    x = makeSpin(w, v[0], step);
    y = makeSpin(w, v[1], step);
    z = makeSpin(w, v[2], step);
    h->addWidget(x); h->addWidget(y); h->addWidget(z);
    return w;
}

static bool ResolveTargetPoint(const std::string& mapName, int ptIdx, float out[3]) {
    FILE* tf = OpenMapSourceHeader(mapName, "map_points.h");
    if (!tf) return false;
    char line[512];
    int idx = 0;
    bool hasX = false, hasZ = false;
    float x = 0.0f, z = 0.0f;
    while (std::fgets(line, sizeof(line), tf)) {
        if (const char* px = std::strstr(line, ".positionX = Q12(")) { std::sscanf(px + 17, "%f", &x); hasX = true; }
        if (const char* pz = std::strstr(line, ".positionZ = Q12(")) { std::sscanf(pz + 17, "%f", &z); z = -z; hasZ = true; }
        if (std::strstr(line, "},") && hasX && hasZ) {
            if (idx == ptIdx) { out[0] = x; out[1] = 0.0f; out[2] = z; std::fclose(tf); return true; }
            idx++;
            hasX = hasZ = false;
        }
    }
    std::fclose(tf);
    return false;
}

static QString DarkStyleSheet() {
    return QStringLiteral(
        "QMainWindow, QDialog { background: #15181e; }"
        "QWidget { color: #e3e7ee; font-size: 9.5pt; }"
        "QMenuBar { background: #11141a; border-bottom: 1px solid #232833; }"
        "QMenuBar::item { padding: 5px 10px; background: transparent; }"
        "QMenuBar::item:selected { background: #22324d; }"
        "QMenu { background: #1a1e26; border: 1px solid #2a3140; padding: 4px; }"
        "QMenu::item { padding: 5px 24px 5px 12px; }"
        "QMenu::item:selected { background: #1f4f8f; }"
        "QMenu::separator { height: 1px; background: #2a3140; margin: 4px 6px; }"
        "QToolBar { background: #171b22; border: none; spacing: 3px; padding: 3px; }"
        "QToolButton { background: #202632; border: 1px solid #2a3140; border-radius: 5px; padding: 4px 7px; }"
        "QToolButton:hover { background: #2a3446; border-color: #3d6fb8; }"
        "QToolButton:checked { background: #1f4f8f; border-color: #4f8fe0; }"
        "QDockWidget { color: #cfd6e2; font-weight: bold; }"
        "QDockWidget::title { background: #1b2029; padding: 5px 8px; border: 1px solid #262d3a; }"
        "QTreeWidget, QListWidget, QPlainTextEdit, QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox {"
        "  background: #141821; border: 1px solid #2a3140; border-radius: 4px; padding: 3px 5px;"
        "  selection-background-color: #1f4f8f; selection-color: #ffffff; }"
        "QTreeWidget::item:selected, QListWidget::item:selected { background: #1f4f8f; }"
        "QPushButton { background: #202632; border: 1px solid #2a3140; border-radius: 5px; padding: 4px 10px; }"
        "QPushButton:hover { background: #2a3446; border-color: #3d6fb8; }"
        "QPushButton:pressed { background: #1f4f8f; }"
        "QCheckBox { spacing: 6px; }"
        "QStatusBar { background: #11141a; border-top: 1px solid #232833; }"
        "QScrollArea { border: none; }"
        "QSplitter::handle { background: #202632; }"
        "QToolTip { background: #1a1e26; color: #e3e7ee; border: 1px solid #2a3140; padding: 3px; }"
    );
}

static QIcon MakeKindIcon(int type) {
    QPixmap pm(24, 24);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    QPen pen(QColor(225, 232, 245), 1.6);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    switch (type) {
        case 0:
            p.drawRect(6, 7, 12, 11);
            p.drawLine(6, 7, 12, 3);
            p.drawLine(18, 7, 21, 4);
            break;
        case 1:
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(70, 210, 100));
            p.drawPolygon(QPolygonF() << QPointF(3, 14) << QPointF(11, 8) << QPointF(21, 14) << QPointF(13, 20));
            break;
        case 2:
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(240, 145, 45));
            p.drawRect(4, 4, 16, 16);
            break;
        case 3:
            p.setPen(QPen(QColor(95, 175, 255), 1.6));
            p.drawRect(3, 8, 12, 9);
            p.setBrush(QColor(95, 175, 255));
            p.setPen(Qt::NoPen);
            p.drawPolygon(QPolygonF() << QPointF(15, 12) << QPointF(22, 7) << QPointF(22, 18));
            break;
        case 4:
            p.setPen(QPen(QColor(255, 215, 65), 2.0));
            p.drawLine(14, 3, 8, 12);
            p.drawLine(8, 12, 14, 12);
            p.drawLine(14, 12, 9, 21);
            break;
        case 5:
            p.setPen(pen);
            p.drawEllipse(QPointF(12, 7), 3.5, 3.5);
            p.drawLine(12, 11, 12, 18);
            p.drawLine(7, 14, 17, 14);
            break;
        case 6:
            p.setPen(QPen(QColor(215, 120, 255), 1.6));
            p.setBrush(QColor(215, 120, 255, 50));
            p.drawPolygon(QPolygonF() << QPointF(12, 4) << QPointF(19, 12) << QPointF(12, 20) << QPointF(5, 12));
            break;
        case 7:
            p.setPen(QPen(QColor(255, 155, 50), 1.6));
            p.drawRect(6, 3, 12, 18);
            p.setBrush(QColor(255, 215, 90));
            p.setPen(Qt::NoPen);
            p.drawEllipse(QPointF(15, 13), 1.8, 1.8);
            break;
        case 8:
            p.drawRect(3, 5, 18, 14);
            p.drawLine(12, 5, 12, 19);
            break;
        default:
            p.setPen(QPen(QColor(140, 200, 255), 1.4));
            p.drawEllipse(QPointF(9, 11), 4.0, 4.0);
            p.drawEllipse(QPointF(15, 10), 4.5, 4.5);
            p.drawLine(8, 16, 6, 20);
            p.drawLine(14, 16, 12, 20);
            break;
    }
    p.end();
    return QIcon(pm);
}

struct EditorApp {
    EditorState st;
    QMainWindow* win = nullptr;
    ViewportWidget* viewport = nullptr;
    ModelViewerWidget* modelViewer = nullptr;
    UvPreview* uvPreview = nullptr;
    QElapsedTimer clock;
    qint64 lastNs = 0;
    QTimer* timer = nullptr;
    bool m_updating = false;
    bool inspectorUndoPushed = false;
    QString lastStatusText;
    QString lastHintText;
    QString lastRightText;

    QTreeWidget* sceneTree = nullptr;
    QLineEdit* sceneFilterEdit = nullptr;
    QCheckBox* sceneGroupChk = nullptr;
    QCheckBox* sceneNearestChk = nullptr;
    QScrollArea* inspectorScroll = nullptr;
    QWidget* inspectorBody = nullptr;
    QLineEdit* modelsFilterEdit = nullptr;
    QListWidget* modelsList = nullptr;
    QLabel* modelsInfoLabel = nullptr;
    QLabel* meshInfoLabel = nullptr;
    QLineEdit* newMeshNameEdit = nullptr;
    QComboBox* editMeshCombo = nullptr;
    QLabel* selectedFaceLabel = nullptr;
    QDoubleSpinBox* vertSpins[3] = {};
    QPlainTextEdit* consoleLog = nullptr;
    QLineEdit* consoleInput = nullptr;
    QLabel* mcpLabel = nullptr;
    QLabel* statusLabel = nullptr;
    QLabel* hintLabel = nullptr;
    QLabel* rightLabel = nullptr;
    QListWidget* mvList = nullptr;
    QLineEdit* mvFilterEdit = nullptr;
    QComboBox* mvFolderCombo = nullptr;
    QLabel* mvInfoLabel = nullptr;
    QCheckBox* mvLitChk = nullptr;
    QCheckBox* mvWireChk = nullptr;
    QCheckBox* mvSkelChk = nullptr;
    QCheckBox* mvSpinChk = nullptr;
    QComboBox* mvAnmCombo = nullptr;
    QComboBox* mvSubCombo = nullptr;
    QPushButton* mvPlayBtn = nullptr;
    QDoubleSpinBox* mvKfSpin = nullptr;
    QDoubleSpinBox* mvFpsSpin = nullptr;
    QListWidget* timList = nullptr;
    QLineEdit* texFilterEdit = nullptr;
    QLabel* texInfoLabel = nullptr;
    QPlainTextEdit* luaEdit = nullptr;
    QLabel* luaStatusLabel = nullptr;
    QListWidget* modList = nullptr;
    QLineEdit* syncDirEdit = nullptr;
    QLabel* modInfoLabel = nullptr;
    QToolButton* mapMenuBtn = nullptr;
    QComboBox* roomCombo = nullptr;
    QCheckBox* weatherFogChk = nullptr;
    QDoubleSpinBox* fogColorSpins[3] = {};
    QDoubleSpinBox* fogStartSpin = nullptr;
    QDoubleSpinBox* fogEndSpin = nullptr;
    QDoubleSpinBox* ambientSpin = nullptr;
    QComboBox* weatherModeCombo = nullptr;
    QListWidget* camZoneList = nullptr;
    QDoubleSpinBox* camPosSpins[3] = {};
    QDoubleSpinBox* camSpeedSpin = nullptr;
    QDoubleSpinBox* camFovSpin = nullptr;
    QCheckBox* camPiPChk = nullptr;
    QLabel* collisionInfoLabel = nullptr;
    QLabel* uvFaceLabel = nullptr;
    QDoubleSpinBox* uvSpins[6] = {};
    QLabel* gridInfoLabel = nullptr;
    QDoubleSpinBox* snapStepSpin = nullptr;
    QCheckBox* snapGridChk = nullptr;
    QCheckBox* snapGeoChk = nullptr;
    QListWidget* backupList = nullptr;
    QLineEdit* storyIdEdit = nullptr;
    QLineEdit* storyTitleEdit = nullptr;
    QLineEdit* storyStartEdit = nullptr;
    QLineEdit* newModIdEdit = nullptr;
    QLineEdit* newModNameEdit = nullptr;
    QComboBox* weatherPresetCombo = nullptr;
    QDoubleSpinBox* zoneSpins[8] = {};
    QListWidget* camObjList = nullptr;
    std::vector<std::pair<QCheckBox*, bool EditorState::*>> layerToggles;
    QLabel* mcpLabel2 = nullptr;
    QLineEdit* renameModEdit = nullptr;
    QComboBox* mvTabCombo = nullptr;
    QLabel* zonesLabel = nullptr;
    QLabel* modCamsLabel = nullptr;
    QCheckBox* camShowZonesChk = nullptr;
    QCheckBox* weatherFogLayerChk = nullptr;
    QAction* actGizmo[4] = {};
    QAction* actPart[4] = {};
    std::vector<std::pair<QAction*, bool EditorState::*>> viewActions;
    QDockWidget* dockInspector = nullptr;
    QDockWidget* dockScene = nullptr;
    QDockWidget* dockModels = nullptr;
    QDockWidget* dockMesh = nullptr;
    QDockWidget* dockTextures = nullptr;
    QDockWidget* dockCollision = nullptr;
    QDockWidget* dockWeather = nullptr;
    QDockWidget* dockUv = nullptr;
    QDockWidget* dockCameras = nullptr;
    QDockWidget* dockLayers = nullptr;
    QDockWidget* dockLua = nullptr;
    QDockWidget* dockMod = nullptr;
    QDockWidget* dockGrid = nullptr;
    QDockWidget* dockConsole = nullptr;
    QDockWidget* dockModelViewer = nullptr;

    // ---- helpers ------------------------------------------------------
    template <typename Fn> void withGL(Fn&& fn) {
        if (!viewport) { fn(); return; }
        viewport->makeCurrent();
        fn();
        viewport->doneCurrent();
    }
    void setStatus(const std::string& s) {
        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "%s", s.c_str());
        updateStatus();
    }
    void syncConsoleLog() {
        if (!consoleLog) return;
        QString text;
        for (const auto& l : st.consoleLog) { text += QString::fromStdString(l); text += '\n'; }
        if (consoleLog->toPlainText() != text) {
            consoleLog->setPlainText(text);
            consoleLog->moveCursor(QTextCursor::End);
        }
    }
    void updateStatus() {
        if (statusLabel) {
            QString t = QString::fromStdString(st.statusMsg);
            if (t != lastStatusText) { lastStatusText = t; statusLabel->setText(t); }
        }
        if (hintLabel) {
            const char* hint = "Select: click an object; drag on empty space for a rectangle";
            if (st.tool == ToolKind::ColFloor) hint = "Collision floor: click two opposite corners (Esc cancels)";
            else if (st.tool == ToolKind::ColWall) hint = "Collision wall: click two opposite corners (Esc cancels)";
            else if (st.tool == ToolKind::Event) hint = "Place Event: click in viewport to place (Esc cancels)";
            else if (st.gizmo == GizmoMode::Move) hint = "Move: drag an arrow; Shift+click adds; Ctrl+Z undo";
            else if (st.gizmo == GizmoMode::Rotate) hint = "Rotate: drag a ring";
            else if (st.gizmo == GizmoMode::Scale) hint = "Scale: drag a knob";
            QString h = QString::fromUtf8(hint);
            if (h != lastHintText) { lastHintText = h; hintLabel->setText("| " + h); }
        }
        if (rightLabel) {
            QString r = QString("%1 sel  |  Snap %2 m  |  Cam %3 %4 %5")
                            .arg(SelectedObjectIndices(st).empty() && st.selectedEventIdx < 0 && st.selectedSpawnIdx < 0 &&
                                 st.selectedWorldIdx < 0 && st.selectedPointIdx < 0 ? 0 : 1)
                            .arg(st.snapStep, 0, 'f', 2)
                            .arg(st.camPos[0], 0, 'f', 1)
                            .arg(st.camPos[1], 0, 'f', 1)
                            .arg(st.camPos[2], 0, 'f', 1);
            if (r != lastRightText) { lastRightText = r; rightLabel->setText(r); }
        }
        if (mcpLabel) {
#ifdef _WIN32
            bool on = g_mcpListen != INVALID_SOCKET;
            mcpLabel->setText(on ? "MCP: ON" : "MCP: OFF");
            mcpLabel->setStyleSheet(on ? "color:#59e681;" : "color:#8a93a3;");
#else
            mcpLabel->setText("");
#endif
        }
    }

    void showHelp() {
        QMessageBox::information(win, "Controls & Shortcuts",
            "Navigation:\n"
            "  Right-click + WASD / Q / E (+ Shift fast) to fly\n"
            "  Left-click object to select; drag X/Y/Z gizmo\n\n"
            "Shortcuts:\n"
            "  Ctrl+S: Save editor_objects.json\n"
            "  Ctrl+Z / Ctrl+Y: Undo / Redo\n"
            "  Ctrl+D: Duplicate | Delete: Remove | F: Fly to\n"
            "  Ctrl+A: Select all | Esc: Select none\n"
            "  M / Shift+M: Mirror X / Mirror Z\n"
            "  Arrows / PgUp / PgDn: Nudge selected object\n"
            "  F1: Help | F2: Rename selected\n\n"
            "Lua API (mods/<id>/scripts/main.lua):\n"
            "  sh.log(msg) | sh.show_message(msg)\n"
            "  sh.get_player_pos() | sh.set_player_pos(x,y,z)\n"
            "  sh.get_health() | sh.set_health(hp)\n"
            "  sh.is_action_pressed()\n"
            "  sh.get_flag(name) | sh.set_flag(name, bool)\n"
            "  sh.get_save_flag(id) | sh.set_save_flag(id, bool)\n"
            "  sh.get_objects() | sh.get_object(id) | sh.load_map(m)\n"
            "  sh.on_trigger(id, kind) callback");
    }

    void placeAtCamera(const char* kind, float sx, float sy, float sz) {
        PushUndo(st);
        EditorObject eo;
        eo.id = std::string(kind) + "_" + std::to_string(st.objects.size() + 1);
        eo.kind = kind;
        eo.pos[0] = st.camPos[0]; eo.pos[1] = 0.0f; eo.pos[2] = st.camPos[2];
        eo.scale[0] = sx; eo.scale[1] = sy; eo.scale[2] = sz;
        eo.roomIdx = (st.activeRoomFilter >= 0) ? st.activeRoomFilter : 0;
        st.objects.push_back(eo);
        st.selectedIdx = (int)st.objects.size() - 1;
        st.multiSelected.clear();
        st.unsaved = true;
        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Created %s at camera.", kind);
        refreshAll();
    }

    void renameSelectedObject() {
        if (st.selectedIdx < 0 || st.selectedIdx >= (int)st.objects.size()) return;
        bool ok = false;
        QString cur = QString::fromStdString(st.objects[st.selectedIdx].id);
        QString nv = QInputDialog::getText(win, "Rename", "Object name:", QLineEdit::Normal, cur, &ok);
        if (ok && !nv.isEmpty() && nv != cur) {
            PushUndo(st);
            st.objects[st.selectedIdx].id = nv.toStdString();
            st.unsaved = true;
            refreshAll();
        }
    }

    void openMap(const std::string& mapName) {
        if (mapName.empty() || mapName == st.currentMap) return;
        if (st.unsaved) {
            QMessageBox box(win);
            box.setWindowTitle("Unsaved changes");
            box.setText(QString("You have unsaved changes on %1.").arg(QString::fromStdString(st.currentMap)));
            QPushButton* saveBtn = box.addButton("Save", QMessageBox::AcceptRole);
            QPushButton* discardBtn = box.addButton("Discard", QMessageBox::DestructiveRole);
            QPushButton* cancelBtn = box.addButton(QMessageBox::Cancel);
            box.exec();
            if (box.clickedButton() == cancelBtn) { syncMapCombo(); return; }
            if (box.clickedButton() == saveBtn) SaveModObjects(st);
            (void)discardBtn;
        }
        st.currentMap = mapName;
        withGL([&]{
            LoadCamZonesFromSource(st);
            LoadModObjects(st);
            LoadFullMap(st, GetMapIpdPrefix(st.currentMap));
        });
        st.pendingLoadMap.clear();
        refreshAll();
    }

    void openMod(const std::string& modId) {
        if (modId.empty() || modId == st.currentMod) return;
        if (st.unsaved) {
            QMessageBox box(win);
            box.setWindowTitle("Unsaved changes");
            box.setText(QString("You have unsaved changes on %1.").arg(QString::fromStdString(st.currentMap)));
            QPushButton* saveBtn = box.addButton("Save", QMessageBox::AcceptRole);
            box.addButton("Discard", QMessageBox::DestructiveRole);
            QPushButton* cancelBtn = box.addButton(QMessageBox::Cancel);
            box.exec();
            if (box.clickedButton() == cancelBtn) return;
            if (box.clickedButton() == saveBtn) SaveModObjects(st);
        }
        st.currentMod = modId;
        LoadModObjects(st);
        LoadLuaScript(st);
        ScanModMeshes(st);
        st.openModMesh = -1;
        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Switched to mod '%s'", modId.c_str());
        refreshAll();
    }

    void syncMapCombo();
    void syncRoomCombo();

    void tick();
    void refreshAll();
    void refreshScene();
    void refreshInspector();
    void refreshModels();
    void refreshTextures();
    void refreshMesh();
    void refreshModelViewer();
    void refreshCameras();
    void refreshModPanel();
    void refreshLua();
    void refreshConsole();
    void refreshUv();
    void refreshLayers();

    void onSceneSelection();
    void onSceneItemChanged(QTreeWidgetItem* it, int col);
    void onSceneContextMenu(const QPoint& pos);

    void buildMenus();
    void buildToolbars();
    void buildDocks();
    QDockWidget* makeDock(const QString& title, const QString& objName, QWidget* content, Qt::DockWidgetArea area);
    QWidget* buildScenePanel();
    QWidget* buildInspectorPanel();
    QWidget* buildModelsPanel();
    QWidget* buildMeshPanel();
    QWidget* buildTexturesPanel();
    QWidget* buildCollisionPanel();
    QWidget* buildWeatherPanel();
    QWidget* buildUvPanel();
    QWidget* buildCamerasPanel();
    QWidget* buildLayersPanel();
    QWidget* buildLuaPanel();
    QWidget* buildModPanel();
    QWidget* buildGridPanel();
    QWidget* buildConsolePanel();
    QWidget* buildModelViewerPanel();

    void buildObjectInspector(QFormLayout* form, int idx);
    void buildMapPointInspector(QFormLayout* form, int idx);
    void buildEventInspector(QFormLayout* form, int idx);
    void buildSpawnInspector(QFormLayout* form, int idx);
    void buildWorldInspector(QFormLayout* form, int idx);

    void doMeshOp(const char* op);
    void addMeshQuad(float x0, float y0, float z0, float x1, float y1, float z1,
                     float x2, float y2, float z2, float x3, float y3, float z3);
};

static const char* const kEditorMapNames[] = {
    "map0_s00", "map0_s01", "map0_s02",
    "map1_s00", "map1_s01", "map1_s02", "map1_s03", "map1_s04", "map1_s05", "map1_s06",
    "map2_s00", "map2_s01", "map2_s02", "map2_s03", "map2_s04",
    "map3_s00", "map3_s01", "map3_s02", "map3_s03", "map3_s04", "map3_s05", "map3_s06",
    "map4_s00", "map4_s01", "map4_s02", "map4_s03", "map4_s04", "map4_s05", "map4_s06",
    "map5_s00", "map5_s01", "map5_s02", "map5_s03",
    "map6_s00", "map6_s01", "map6_s02", "map6_s03", "map6_s04", "map6_s05",
    "map7_s01", "map7_s02", "map7_s03",
};

QDockWidget* EditorApp::makeDock(const QString& title, const QString& objName, QWidget* content, Qt::DockWidgetArea area) {
    auto* dock = new QDockWidget(title, win);
    dock->setObjectName(objName);
    dock->setWidget(content);
    dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable | QDockWidget::DockWidgetClosable);
    win->addDockWidget(area, dock);
    return dock;
}

void EditorApp::buildMenus() {
    QMenuBar* mb = win->menuBar();
    QMenu* fileMenu = mb->addMenu("&File");
    fileMenu->addAction("Save", QKeySequence("Ctrl+S"), win, [this] { SaveModObjects(st); refreshAll(); });
    fileMenu->addAction("Open Mod Folder...", QKeySequence("Ctrl+O"), win, [this] {
        QString startDir = QCoreApplication::applicationDirPath() + "/mods";
        QString dir = QFileDialog::getExistingDirectory(win, "Open Mod Folder", startDir);
        if (dir.isEmpty()) return;
        QFileInfo fi(dir);
        QString modName = fi.fileName();
        QString dstDir = QCoreApplication::applicationDirPath() + "/mods/" + modName;
        if (QDir(dir).canonicalPath() != QDir(dstDir).canonicalPath() && !QDir(dstDir).exists()) {
            std::error_code ec;
            fs::create_directories(dstDir.toStdString(), ec);
            fs::copy(dir.toStdString(), dstDir.toStdString(), fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        }
        st.currentMod = modName.toStdString();
        LoadModObjects(st);
        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Opened mod: %s", st.currentMod.c_str());
        refreshAll();
    });
    fileMenu->addAction("Load Full Map", win, [this] {
        withGL([&] { LoadFullMap(st, GetMapIpdPrefix(st.currentMap)); });
        refreshAll();
    });
    fileMenu->addSeparator();
    fileMenu->addAction("Exit", win, [this] { win->close(); });

    QMenu* editMenu = mb->addMenu("&Edit");
    editMenu->addAction("Undo", QKeySequence("Ctrl+Z"), win, [this] { DoUndo(st); refreshAll(); });
    editMenu->addAction("Redo", QKeySequence("Ctrl+Y"), win, [this] { DoRedo(st); refreshAll(); });
    editMenu->addSeparator();
    editMenu->addAction("Cut", QKeySequence("Ctrl+X"), win, [this] { CopySelected(st, true); refreshAll(); });
    editMenu->addAction("Copy", QKeySequence("Ctrl+C"), win, [this] { CopySelected(st, false); updateStatus(); });
    editMenu->addAction("Paste", QKeySequence("Ctrl+V"), win, [this] { PasteClipboard(st); refreshAll(); });
    editMenu->addAction("Duplicate", QKeySequence("Ctrl+D"), win, [this] {
        if (st.selectedIdx < 0 || st.selectedIdx >= (int)st.objects.size()) return;
        PushUndo(st);
        EditorObject copy = st.objects[st.selectedIdx];
        copy.id += "_copy";
        copy.pos[0] += 1.0f;
        st.objects.push_back(copy);
        st.selectedIdx = (int)st.objects.size() - 1;
        st.unsaved = true;
        refreshAll();
    });
    editMenu->addAction("Delete", win, [this] {
        if (st.selectedIdx < 0 || st.selectedIdx >= (int)st.objects.size()) return;
        PushUndo(st);
        st.objects.erase(st.objects.begin() + st.selectedIdx);
        st.selectedIdx = -1;
        st.multiSelected.clear();
        st.unsaved = true;
        refreshAll();
    });
    editMenu->addSeparator();
    editMenu->addAction("Select all", QKeySequence("Ctrl+A"), win, [this] {
        st.multiSelected.clear();
        for (int i = 0; i < (int)st.objects.size(); ++i) st.multiSelected.push_back(i);
        st.selectedIdx = -1;
        refreshAll();
    });
    editMenu->addAction("Select none (Esc)", win, [this] {
        st.selectedIdx = -1;
        st.multiSelected.clear();
        st.selectedEventIdx = -1;
        st.selectedSpawnIdx = -1;
        st.selectedPointIdx = -1;
        st.selectedWorldIdx = -1;
        st.tool = ToolKind::None;
        st.toolPoints.clear();
        refreshAll();
    });
    editMenu->addSeparator();
    QAction* mirrorCursorAct = editMenu->addAction("Mirror about 3D cursor");
    mirrorCursorAct->setCheckable(true);
    QObject::connect(mirrorCursorAct, &QAction::toggled, win, [this](bool v) { st.mirrorAboutCursor = v; });
    editMenu->addAction("Mirror X (M)", win, [this] {
        bool any = false;
        PushUndo(st);
        auto mirrorOne = [&](int idx) {
            if (idx < 0 || idx >= (int)st.objects.size()) return;
            float pivot = (st.mirrorAboutCursor && st.hasCursor) ? st.cursorPos[0] : 0.0f;
            st.objects[idx].pos[0] = 2.0f * pivot - st.objects[idx].pos[0];
            st.objects[idx].rot[1] = -st.objects[idx].rot[1];
            any = true;
        };
        if (st.selectedIdx >= 0) mirrorOne(st.selectedIdx);
        for (int idx : st.multiSelected) mirrorOne(idx);
        if (!any) st.undoStack.pop_back();
        else st.unsaved = true;
        refreshAll();
    });
    editMenu->addAction("Mirror Z (Shift+M)", win, [this] {
        bool any = false;
        PushUndo(st);
        auto mirrorOne = [&](int idx) {
            if (idx < 0 || idx >= (int)st.objects.size()) return;
            float pivot = (st.mirrorAboutCursor && st.hasCursor) ? st.cursorPos[2] : 0.0f;
            st.objects[idx].pos[2] = 2.0f * pivot - st.objects[idx].pos[2];
            st.objects[idx].rot[1] = -st.objects[idx].rot[1];
            any = true;
        };
        if (st.selectedIdx >= 0) mirrorOne(st.selectedIdx);
        for (int idx : st.multiSelected) mirrorOne(idx);
        if (!any) st.undoStack.pop_back();
        else st.unsaved = true;
        refreshAll();
    });
    editMenu->addAction("Drop to floor", win, [this] { DropSelectedToFloor(st); refreshAll(); });

    QMenu* createMenu = mb->addMenu("&Create");
    createMenu->addAction("Model", win, [this] { placeAtCamera("model", 1, 1, 1); });
    createMenu->addAction("Collision Floor", win, [this] { placeAtCamera("floor", 4, 0.2f, 4); });
    createMenu->addAction("Collision Wall", win, [this] { placeAtCamera("wall", 4, 2, 0.2f); });
    createMenu->addAction("Camera Zone", win, [this] { placeAtCamera("camera", 1, 1, 1); });
    {
        QMenu* evMenu = createMenu->addMenu("Event / Trigger");
        auto startPlaceEvent = [this](const char* preset, const char* label) {
            st.tool = ToolKind::Event;
            if (viewport) viewport->pendingEventPreset = preset;
            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Place %s: click in viewport (Esc cancels)", label);
            refreshAll();
        };
        evMenu->addAction("Custom Trigger", win, [startPlaceEvent] { startPlaceEvent("custom", "Custom Trigger"); });
        evMenu->addSeparator();

        QMenu* doorsMenu = evMenu->addMenu("Doors && Warps");
        doorsMenu->addAction("Door Jammed", win, [startPlaceEvent] { startPlaceEvent("door_jammed", "Door Jammed"); });
        doorsMenu->addAction("Door Locked", win, [startPlaceEvent] { startPlaceEvent("door_locked", "Door Locked"); });
        doorsMenu->addAction("Door Unlocked", win, [startPlaceEvent] { startPlaceEvent("door_unlocked", "Door Unlocked"); });
        doorsMenu->addAction("Elevator", win, [startPlaceEvent] { startPlaceEvent("elevator", "Elevator"); });
        doorsMenu->addAction("Stairs / Ladder", win, [startPlaceEvent] { startPlaceEvent("stairs", "Stairs / Ladder"); });
        doorsMenu->addAction("Gate / Fence", win, [startPlaceEvent] { startPlaceEvent("gate", "Gate / Fence"); });

        QMenu* itemsMenu = evMenu->addMenu("Items && Save");
        itemsMenu->addAction("Save Pad", win, [startPlaceEvent] { startPlaceEvent("save_pad", "Save Pad"); });
        itemsMenu->addAction("Map Pickup", win, [startPlaceEvent] { startPlaceEvent("map_pickup", "Map Pickup"); });
        itemsMenu->addAction("Item / Key Pickup", win, [startPlaceEvent] { startPlaceEvent("item_pickup", "Item / Key Pickup"); });

        QMenu* inspectMenu = evMenu->addMenu("Inspect && Notes");
        inspectMenu->addAction("Message / Inspect", win, [startPlaceEvent] { startPlaceEvent("message", "Message / Inspect"); });
        inspectMenu->addAction("Note / Memo", win, [startPlaceEvent] { startPlaceEvent("note_memo", "Note / Memo"); });
        inspectMenu->addAction("Picture / Sign", win, [startPlaceEvent] { startPlaceEvent("picture_sign", "Picture / Sign"); });

        QMenu* storyMenu = evMenu->addMenu("Cutscenes && Story");
        storyMenu->addAction("Cutscene / Dialogue", win, [startPlaceEvent] { startPlaceEvent("cutscene", "Cutscene / Dialogue"); });
        storyMenu->addAction("Boss / Encounter", win, [startPlaceEvent] { startPlaceEvent("boss_event", "Boss / Encounter"); });
        storyMenu->addAction("NPC Event", win, [startPlaceEvent] { startPlaceEvent("npc_event", "NPC Event"); });

        QMenu* soundMenu = evMenu->addMenu("Sound && Atmosphere");
        soundMenu->addAction("SFX / Sound Trigger", win, [startPlaceEvent] { startPlaceEvent("sfx_trigger", "SFX Trigger"); });
        soundMenu->addAction("Music / Ambience", win, [startPlaceEvent] { startPlaceEvent("music_ambience", "Music / Ambience"); });
        soundMenu->addAction("Alarm / Bell", win, [startPlaceEvent] { startPlaceEvent("alarm_bell", "Alarm / Bell"); });

        QMenu* miscMenu = evMenu->addMenu("Misc && Puzzles");
        miscMenu->addAction("Switch / Lever", win, [startPlaceEvent] { startPlaceEvent("switch_lever", "Switch / Lever"); });
        miscMenu->addAction("Puzzle Trigger", win, [startPlaceEvent] { startPlaceEvent("puzzle_trigger", "Puzzle Trigger"); });
    }
    createMenu->addAction("Spawn (Chara)", win, [this] { placeAtCamera("spawn", 0.8f, 1.8f, 0.8f); });
    createMenu->addAction("Pickup (Item)", win, [this] { placeAtCamera("pickup", 1, 1, 1); });
    createMenu->addAction("Door", win, [this] { placeAtCamera("door", 1, 2.2f, 0.2f); });
    createMenu->addAction("Room", win, [this] { placeAtCamera("room", 10, 4, 10); });
    createMenu->addAction("Weather Zone", win, [this] { placeAtCamera("weather", 8, 4, 8); });

    QMenu* viewMenu = mb->addMenu("&View");
    auto addViewToggle = [&](const char* label, bool EditorState::* field) {
        QAction* a = viewMenu->addAction(label);
        a->setCheckable(true);
        a->setChecked(st.*field);
        QObject::connect(a, &QAction::triggered, win, [this, field](bool v) { st.*field = v; refreshLayers(); if (viewport) viewport->update(); });
        viewActions.push_back({a, field});
    };
    addViewToggle("Grid", &EditorState::showGrid);
    addViewToggle("Ground / Asphalt", &EditorState::showGround);
    addViewToggle("Wireframe", &EditorState::showWireframe);
    addViewToggle("Models", &EditorState::showModels);
    addViewToggle("Collision", &EditorState::showCollision);
    addViewToggle("Cameras", &EditorState::showCameras);
    addViewToggle("Billboards / Foliage", &EditorState::showBillboards);
    addViewToggle("Rooms", &EditorState::showRooms);
    addViewToggle("World objects", &EditorState::showWorldObjects);
    addViewToggle("Spawns", &EditorState::showSpawns);
    addViewToggle("Doors", &EditorState::showDoors);
    addViewToggle("Events", &EditorState::showEvents);
    addViewToggle("Map points", &EditorState::showMapPoints);
    viewMenu->addSeparator();
    viewMenu->addAction("Save layout", win, [this] {
        QSettings s("SilentHillPC", "MapEditor");
        s.setValue("ui/state", win->saveState());
        s.setValue("ui/geometry", win->saveGeometry());
        setStatus("Layout saved");
    });
    viewMenu->addAction("Reset layout", win, [this] {
        QSettings s("SilentHillPC", "MapEditor");
        s.remove("ui/state");
        s.remove("ui/geometry");
        for (QDockWidget* d : { dockInspector, dockScene, dockModels, dockMesh, dockTextures, dockCollision, dockWeather,
                                dockUv, dockCameras, dockLayers, dockLua, dockMod, dockGrid, dockConsole, dockModelViewer }) {
            if (!d) continue;
            d->setFloating(false);
            d->show();
        }
        win->addDockWidget(Qt::LeftDockWidgetArea, dockScene);
        win->addDockWidget(Qt::LeftDockWidgetArea, dockModels);
        win->addDockWidget(Qt::LeftDockWidgetArea, dockMod);
        win->addDockWidget(Qt::LeftDockWidgetArea, dockGrid);
        win->tabifyDockWidget(dockScene, dockModels);
        win->tabifyDockWidget(dockModels, dockMod);
        win->tabifyDockWidget(dockMod, dockGrid);
        win->addDockWidget(Qt::RightDockWidgetArea, dockInspector);
        for (QDockWidget* d : { dockMesh, dockTextures, dockUv, dockCollision, dockWeather, dockLayers, dockCameras, dockLua, dockConsole }) {
            win->addDockWidget(Qt::RightDockWidgetArea, d);
            win->tabifyDockWidget(dockInspector, d);
        }
        win->addDockWidget(Qt::BottomDockWidgetArea, dockModelViewer);
        dockScene->raise();
        dockInspector->raise();
        setStatus("Layout reset");
    });

    QMenu* helpMenu = mb->addMenu("&Help");
    helpMenu->addAction("Controls & Shortcuts", QKeySequence("F1"), win, [this] { showHelp(); });
}

void EditorApp::buildToolbars() {
    QToolBar* tb = new QToolBar("Main", win);
    tb->setObjectName("MainToolbar");
    tb->setMovable(false);
    win->addToolBar(Qt::TopToolBarArea, tb);
    tb->addAction("Save", win, [this] { SaveModObjects(st); refreshAll(); });
    tb->addAction("Undo", win, [this] { DoUndo(st); refreshAll(); });
    tb->addAction("Redo", win, [this] { DoRedo(st); refreshAll(); });
    tb->addSeparator();

    auto* gizmoGroup = new QActionGroup(win);
    gizmoGroup->setExclusive(true);
    const char* gizmoNames[4] = { "Select", "Move", "Rotate", "Scale" };
    for (int i = 0; i < 4; ++i) {
        QAction* a = tb->addAction(gizmoNames[i]);
        a->setCheckable(true);
        a->setChecked((int)st.gizmo == i);
        gizmoGroup->addAction(a);
        actGizmo[i] = a;
        QObject::connect(a, &QAction::triggered, win, [this, i] { st.gizmo = (GizmoMode)i; updateStatus(); });
    }
    tb->addSeparator();
    auto* partGroup = new QActionGroup(win);
    partGroup->setExclusive(true);
    const char* partNames[4] = { "Obj", "Pts", "Edg", "Fac" };
    for (int i = 0; i < 4; ++i) {
        QAction* a = tb->addAction(partNames[i]);
        a->setCheckable(true);
        a->setChecked((int)st.part == i);
        partGroup->addAction(a);
        actPart[i] = a;
        QObject::connect(a, &QAction::triggered, win, [this, i] { st.part = (PartMode)i; updateStatus(); });
    }
    tb->addSeparator();
    snapGridChk = new QCheckBox("Snap", win);
    snapGridChk->setChecked(st.snapGrid);
    QObject::connect(snapGridChk, &QCheckBox::toggled, win, [this](bool v) { st.snapGrid = v; });
    tb->addWidget(snapGridChk);
    snapStepSpin = makeSpin(win, st.snapStep, 0.05, 0.05, 4.0);
    snapStepSpin->setDecimals(2);
    snapStepSpin->setFixedWidth(66);
    QObject::connect(snapStepSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [this](double v) { st.snapStep = (float)v; updateStatus(); });
    tb->addWidget(snapStepSpin);
    snapGeoChk = new QCheckBox("Snap geo", win);
    snapGeoChk->setChecked(st.snapGeo);
    snapGeoChk->setToolTip("Snap moves to map mesh vertices and other objects' corners");
    QObject::connect(snapGeoChk, &QCheckBox::toggled, win, [this](bool v) { st.snapGeo = v; });
    tb->addWidget(snapGeoChk);
    tb->addSeparator();
    auto addChk = [&](const char* label, bool EditorState::* field, const char* tip) {
        auto* c = new QCheckBox(label, win);
        c->setChecked(st.*field);
        if (tip) c->setToolTip(tip);
        QObject::connect(c, &QCheckBox::toggled, win, [this, field](bool v) { st.*field = v; refreshLayers(); if (viewport) viewport->update(); });
        tb->addWidget(c);
    };
    addChk("Wire", &EditorState::showWireframe, "Show wireframe overlay on map geometry");
    addChk("Col", &EditorState::showCollision, "Show walkable & wall collision overlay");
    addChk("Cam", &EditorState::showCameras, "Show camera trigger zones");
    addChk("BB", &EditorState::showBillboards, "Show billboard sprites & markers");
    tb->addSeparator();
    auto* loadMapAct = tb->addAction("Load Map", win, [this] {
        withGL([&] { LoadFullMap(st, GetMapIpdPrefix(st.currentMap)); });
        refreshAll();
    });
    loadMapAct->setToolTip("Load all cells/rooms of the selected map from the game disc");
    auto mapFriendlyName = [](const char* id) -> const char* {
        static const struct { const char* id; const char* label; } kNames[] = {
            {"map0_s00", "map0_s00 — Old Silent Hill (intro)"},
            {"map0_s01", "map0_s01 — Cafe 5to2"},
            {"map0_s02", "map0_s02 — Old SH (bonus areas)"},
            {"map1_s00", "map1_s00 — School 1F / courtyard"},
            {"map1_s01", "map1_s01 — School 2F"},
            {"map1_s02", "map1_s02 — Alt. School 1F"},
            {"map1_s03", "map1_s03 — Alt. School 2F / roof"},
            {"map1_s04", "map1_s04 — Alt. School boiler"},
            {"map1_s05", "map1_s05 — Split Head boss"},
            {"map1_s06", "map1_s06 — School (after boss)"},
            {"map2_s00", "map2_s00 — Old SH streets"},
            {"map2_s01", "map2_s01 — Balkan Church"},
            {"map2_s02", "map2_s02 — Bridge / Central SH"},
            {"map2_s03", "map2_s03 — Old SH / Gas Station"},
            {"map2_s04", "map2_s04 — Police Station"},
            {"map3_s00", "map3_s00 — Hospital entrance"},
            {"map3_s01", "map3_s01 — Hospital 1F / basement"},
            {"map3_s02", "map3_s02 — Hospital 2F / 3F"},
            {"map3_s03", "map3_s03 — Alt. Hospital 3F / 2F"},
            {"map3_s04", "map3_s04 — Alt. Hospital 1F"},
            {"map3_s05", "map3_s05 — Alt. Hospital basement"},
            {"map3_s06", "map3_s06 — Hospital return"},
            {"map4_s00", "map4_s00 — Central SH streets"},
            {"map4_s01", "map4_s01 — Green Lion Antiques"},
            {"map4_s02", "map4_s02 — Alt. Mall"},
            {"map4_s03", "map4_s03 — Mall / Twinfeeler boss"},
            {"map4_s04", "map4_s04 — Alt. Hospital dream"},
            {"map4_s05", "map4_s05 — Moth boss"},
            {"map4_s06", "map4_s06 — Resort Area bridge"},
            {"map5_s00", "map5_s00 — Sewers (lower/upper)"},
            {"map5_s01", "map5_s01 — Sewers exit"},
            {"map5_s02", "map5_s02 — Annie's Bar / Runner"},
            {"map5_s03", "map5_s03 — Norman's Motel"},
            {"map6_s00", "map6_s00 — Resort Area streets"},
            {"map6_s01", "map6_s01 — Boat / Lighthouse"},
            {"map6_s02", "map6_s02 — Resort Area pier"},
            {"map6_s03", "map6_s03 — Sewer to Park"},
            {"map6_s04", "map6_s04 — Amusement Park"},
            {"map6_s05", "map6_s05 — Carousel (Cybil boss)"},
            {"map7_s00", "map7_s00 — Nowhere (1)"},
            {"map7_s01", "map7_s01 — Nowhere (2)"},
            {"map7_s02", "map7_s02 — Nowhere (Alessa/Dahlia)"},
            {"map7_s03", "map7_s03 — Nowhere (Final boss)"},
        };
        for (const auto& e : kNames) if (std::strcmp(e.id, id) == 0) return e.label;
        return id;
    };
    mapMenuBtn = new QToolButton(win);
    mapMenuBtn->setPopupMode(QToolButton::InstantPopup);
    mapMenuBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    mapMenuBtn->setFixedWidth(108);
    mapMenuBtn->setToolTip("Choose Silent Hill 1 map (grouped map0..map7)");
    auto* mapMenu = new QMenu(mapMenuBtn);
    QMenu* groupMenus[8] = { nullptr };
    for (int g = 0; g < 8; ++g) {
        groupMenus[g] = mapMenu->addMenu(QString("map%1").arg(g));
    }
    for (const char* mn : kEditorMapNames) {
        QString id = QString::fromUtf8(mn);
        int g = (id.size() >= 4 && id.startsWith("map")) ? (id[3].unicode() - '0') : 0;
        if (g < 0 || g > 7) g = 0;
        QAction* act = groupMenus[g]->addAction(QString::fromUtf8(mapFriendlyName(mn)));
        act->setCheckable(true);
        act->setData(id);
        QObject::connect(act, &QAction::triggered, win, [this, id] {
            openMap(id.toStdString());
        });
    }
    mapMenuBtn->setMenu(mapMenu);
    mapMenuBtn->setText(QString::fromStdString(st.currentMap) + "  ▾");
    tb->addWidget(mapMenuBtn);
    roomCombo = new QComboBox(win);
    roomCombo->setFixedWidth(210);
    roomCombo->setToolTip("Jump camera to any map point/room in the current map");
    QObject::connect(roomCombo, QOverload<int>::of(&QComboBox::activated), win, [this](int idx) {
        if (idx < 0) return;
        int r = roomCombo->itemData(idx).toInt();
        if (r >= 0 && r < (int)st.mapPoints.size()) {
            const auto& mp = st.mapPoints[r];
            st.camPos[0] = mp.x;
            st.camPos[1] = 5.5f;
            st.camPos[2] = mp.z + 8.0f;
            st.camPitch = -0.45f;
            st.camYaw = 0.0f;
            st.selectedPointIdx = r;
            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Point %d (%.1f, %.1f m)", mp.idx, mp.x, -mp.z);
        }
        refreshAll();
    });
    tb->addWidget(roomCombo);
    tb->addSeparator();
    tb->addAction("Test Here", win, [this] {
        SaveModObjects(st);
        std::string exePath = QCoreApplication::applicationDirPath().toStdString() + "/SilentHillPC.exe";
        float sx = st.camPos[0], sy = 0.0f, sz = st.camPos[2];
        if (st.selectedIdx >= 0 && st.selectedIdx < (int)st.objects.size() &&
            st.objects[st.selectedIdx].kind == "spawn") {
            sx = st.objects[st.selectedIdx].pos[0];
            sy = st.objects[st.selectedIdx].pos[1];
            sz = st.objects[st.selectedIdx].pos[2];
        }
        char cmd[768];
        std::snprintf(cmd, sizeof(cmd), "start \"\" \"%s\" --mod %s --map %s --spawn %.2f %.2f %.2f",
                      exePath.c_str(), st.currentMod.c_str(), st.currentMap.c_str(), sx, sy, sz);
        std::system(cmd);
        setStatus("Testing " + st.currentMap + " at (" + std::to_string((int)sx) + ", " + std::to_string((int)sy) + ", " + std::to_string((int)sz) + ")");
    });
    tb->addAction("Play Mod", win, [this] {
        SaveModObjects(st);
        std::string exePath = QCoreApplication::applicationDirPath().toStdString() + "/SilentHillPC.exe";
        char cmd[768];
        std::snprintf(cmd, sizeof(cmd), "start \"\" \"%s\" --mod %s", exePath.c_str(), st.currentMod.c_str());
        std::system(cmd);
    });
    tb->addSeparator();
    mcpLabel = new QLabel(win);
    mcpLabel->setContentsMargins(6, 0, 6, 0);
    tb->addWidget(mcpLabel);

    QToolBar* tools = new QToolBar("Tools", win);
    tools->setObjectName("ToolStrip");
    tools->setMovable(false);
    tools->setOrientation(Qt::Vertical);
    tools->setIconSize(QSize(22, 22));
    tools->setToolButtonStyle(Qt::ToolButtonIconOnly);
    win->addToolBar(Qt::LeftToolBarArea, tools);
    struct ToolDef { const char* tip; const char* kind; int icon; float sx, sy, sz; };
    static const ToolDef kTools[] = {
        { "Place Model", "model", 0, 1, 1, 1 },
        { "Place Floor", "floor", 1, 4, 0.2f, 4 },
        { "Place Wall", "wall", 2, 4, 2, 0.2f },
        { "Place Camera", "camera", 3, 1, 1, 1 },
        { "Place Event Trigger", "event", 4, 1, 1, 1 },
        { "Place Spawn / Character", "spawn", 5, 0.8f, 1.8f, 0.8f },
        { "Place Pickup Item", "pickup", 6, 1, 1, 1 },
        { "Place Door / Transition", "door", 7, 1, 2.2f, 0.2f },
        { "Place Room Volume", "room", 8, 10, 4, 10 },
        { "Place Weather Zone", "weather", 9, 8, 4, 8 },
    };
    for (const auto& td : kTools) {
        QAction* a = tools->addAction(MakeKindIcon(td.icon), td.tip);
        QObject::connect(a, &QAction::triggered, win, [this, td] { placeAtCamera(td.kind, td.sx, td.sy, td.sz); });
    }
}

void EditorApp::buildDocks() {
    dockScene = makeDock("Scene", "SceneDock", buildScenePanel(), Qt::LeftDockWidgetArea);
    dockModels = makeDock("Models", "ModelsDock", buildModelsPanel(), Qt::LeftDockWidgetArea);
    dockMod = makeDock("Mod", "ModDock", buildModPanel(), Qt::LeftDockWidgetArea);
    dockGrid = makeDock("Grid & point", "GridDock", buildGridPanel(), Qt::LeftDockWidgetArea);
    win->tabifyDockWidget(dockScene, dockModels);
    win->tabifyDockWidget(dockModels, dockMod);
    win->tabifyDockWidget(dockMod, dockGrid);

    dockInspector = makeDock("Inspector", "InspectorDock", buildInspectorPanel(), Qt::RightDockWidgetArea);
    dockMesh = makeDock("Mesh", "MeshDock", buildMeshPanel(), Qt::RightDockWidgetArea);
    dockUv = makeDock("UV Editor", "UvDock", buildUvPanel(), Qt::RightDockWidgetArea);
    dockTextures = makeDock("Textures", "TexturesDock", buildTexturesPanel(), Qt::RightDockWidgetArea);
    dockCollision = makeDock("Collision", "CollisionDock", buildCollisionPanel(), Qt::RightDockWidgetArea);
    dockWeather = makeDock("Weather", "WeatherDock", buildWeatherPanel(), Qt::RightDockWidgetArea);
    dockLayers = makeDock("Layers", "LayersDock", buildLayersPanel(), Qt::RightDockWidgetArea);
    dockCameras = makeDock("Cameras", "CamerasDock", buildCamerasPanel(), Qt::RightDockWidgetArea);
    dockLua = makeDock("Lua Editor", "LuaDock", buildLuaPanel(), Qt::RightDockWidgetArea);
    dockConsole = makeDock("Console", "ConsoleDock", buildConsolePanel(), Qt::RightDockWidgetArea);
    for (QDockWidget* d : { dockMesh, dockUv, dockTextures, dockCollision, dockWeather, dockLayers, dockCameras, dockLua, dockConsole }) {
        win->tabifyDockWidget(dockInspector, d);
    }
    dockModelViewer = makeDock("Model viewer", "ModelViewerDock", buildModelViewerPanel(), Qt::BottomDockWidgetArea);
    dockModelViewer->setMinimumHeight(60);
    dockModelViewer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    win->setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
    win->setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
    win->setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowNestedDocks | QMainWindow::AllowTabbedDocks);
    for (QTabBar* tb : win->findChildren<QTabBar*>()) {
        tb->setElideMode(Qt::ElideNone);
        tb->setUsesScrollButtons(true);
    }
    dockScene->raise();
    dockInspector->raise();
}

void EditorApp::syncMapCombo() {
    if (!mapMenuBtn) return;
    QString cur = QString::fromStdString(st.currentMap);
    mapMenuBtn->setText(cur + "  ▾");
    if (QMenu* m = mapMenuBtn->menu()) {
        for (QAction* gm : m->actions()) {
            if (QMenu* sub = gm->menu()) {
                for (QAction* act : sub->actions()) {
                    act->setChecked(act->data().toString() == cur);
                }
            }
        }
    }
}

void EditorApp::syncRoomCombo() {
    if (!roomCombo) return;
    QSignalBlocker b(roomCombo);
    roomCombo->clear();
    roomCombo->addItem(QString("Points (%1)").arg(st.mapPoints.size()), -1);
    for (int i = 0; i < (int)st.mapPoints.size(); ++i) {
        const auto& mp = st.mapPoints[i];
        QString label = QString("point %1   %2, %3 m").arg(mp.idx).arg(mp.x, 0, 'f', 1).arg(-mp.z, 0, 'f', 1);
        for (const auto& ev : st.mapEvents) {
            if (ev.poi == mp.idx && !ev.label.empty()) {
                label += QString("  — %1").arg(QString::fromStdString(ev.label));
                break;
            }
        }
        roomCombo->addItem(label, i);
    }
}

void EditorApp::refreshAll() {
    m_updating = true;
    refreshScene();
    refreshInspector();
    refreshModels();
    refreshMesh();
    refreshTextures();
    refreshLayers();
    refreshCameras();
    refreshLua();
    refreshConsole();
    refreshModPanel();
    refreshModelViewer();
    refreshUv();
    syncMapCombo();
    syncRoomCombo();
    for (auto& va : viewActions) va.first->setChecked(st.*(va.second));
    if (snapGridChk) snapGridChk->setChecked(st.snapGrid);
    if (snapGeoChk) snapGeoChk->setChecked(st.snapGeo);
    if (snapStepSpin) { QSignalBlocker b(snapStepSpin); snapStepSpin->setValue(st.snapStep); }
    for (int i = 0; i < 4; ++i) {
        if (actGizmo[i]) actGizmo[i]->setChecked((int)st.gizmo == i);
        if (actPart[i]) actPart[i]->setChecked((int)st.part == i);
    }
    m_updating = false;
    updateStatus();
    if (viewport) viewport->update();
    if (modelViewer) modelViewer->update();
    if (uvPreview) uvPreview->update();
}

void EditorApp::tick() {
    qint64 now = clock.nsecsElapsed();
    float dt = (float)(now - lastNs) / 1e9f;
    lastNs = now;
    if (dt <= 0.0f || dt > 0.1f) dt = 1.0f / 60.0f;
#ifdef _WIN32
    McpPoll(st);
#endif
    st.weatherTime += dt;
    if (viewport) viewport->tickCamera(dt);
    if (modelViewer && !st.mvAssetName.empty()) {
        bool dirty = false;
        if (st.mvIsChara && st.mvAnimPlaying && st.mvAnimKeyframeCount > 0) {
            st.mvAnimTime += dt * st.mvAnimFps;
            if (st.mvAnimTime >= (float)st.mvAnimKeyframeCount) st.mvAnimTime -= (float)st.mvAnimKeyframeCount;
            EvalCharaPose(st, false);
            dirty = true;
        }
        if (st.mvSpin) { st.mvYaw += dt * 0.8f; dirty = true; }
        if (dirty) modelViewer->update();
    }
    if (!st.pendingLoadMap.empty()) {
        if (--st.pendingLoadFrames <= 0) {
            std::string m = st.pendingLoadMap;
            st.pendingLoadMap.clear();
            st.currentMap = m;
            withGL([&] {
                LoadCamZonesFromSource(st);
                LoadModObjects(st);
                LoadFullMap(st, GetMapIpdPrefix(st.currentMap));
            });
            refreshAll();
        }
    }
    if (viewport) viewport->update();
    updateStatus();
    syncConsoleLog();
}

// ---------------------------------------------------------------------------
// Scene outliner
// ---------------------------------------------------------------------------
static QIcon KindColorIcon(const std::string& k) {
    QColor c(220, 225, 235);
    if (k == "model") c = QColor(140, 200, 255);
    else if (k == "mesh") c = QColor(120, 230, 210);
    else if (k == "floor") c = QColor(80, 220, 120);
    else if (k == "wall") c = QColor(255, 140, 60);
    else if (k == "camera") c = QColor(100, 170, 255);
    else if (k == "room") c = QColor(190, 120, 255);
    else if (k == "weather") c = QColor(130, 210, 255);
    else if (k == "event") c = QColor(255, 215, 80);
    else if (k == "spawn") c = QColor(255, 130, 200);
    else if (k == "pickup") c = QColor(215, 120, 255);
    else if (k == "door") c = QColor(255, 160, 60);
    else if (k == "hidden") c = QColor(130, 130, 140);
    QPixmap pm(12, 12);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    p.drawRoundedRect(1, 1, 10, 10, 2, 2);
    p.end();
    return QIcon(pm);
}

QWidget* EditorApp::buildScenePanel() {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(6, 6, 6, 6);
    v->setSpacing(4);
    sceneFilterEdit = new QLineEdit(w);
    sceneFilterEdit->setPlaceholderText("Filter...");
    sceneFilterEdit->setClearButtonEnabled(true);
    v->addWidget(sceneFilterEdit);
    auto* row = new QHBoxLayout();
    auto* undoBtn = new QPushButton("Undo", w);
    auto* redoBtn = new QPushButton("Redo", w);
    row->addWidget(undoBtn);
    row->addWidget(redoBtn);
    sceneGroupChk = new QCheckBox("Group", w);
    sceneNearestChk = new QCheckBox("Nearest", w);
    row->addWidget(sceneGroupChk);
    row->addWidget(sceneNearestChk);
    v->addLayout(row);
    sceneTree = new QTreeWidget(w);
    sceneTree->setColumnCount(3);
    sceneTree->header()->hide();
    sceneTree->setColumnWidth(0, 24);
    sceneTree->setColumnWidth(1, 24);
    sceneTree->setSelectionMode(QAbstractItemView::SingleSelection);
    sceneTree->setUniformRowHeights(true);
    sceneTree->setContextMenuPolicy(Qt::CustomContextMenu);
    sceneTree->setIndentation(14);
    v->addWidget(sceneTree, 1);
    QObject::connect(sceneFilterEdit, &QLineEdit::textChanged, win, [this](const QString& t) {
        if (m_updating) return;
        std::snprintf(st.sceneFilter, sizeof(st.sceneFilter), "%s", t.toUtf8().constData());
        refreshScene();
    });
    QObject::connect(undoBtn, &QPushButton::clicked, win, [this] { DoUndo(st); refreshAll(); });
    QObject::connect(redoBtn, &QPushButton::clicked, win, [this] { DoRedo(st); refreshAll(); });
    QObject::connect(sceneGroupChk, &QCheckBox::toggled, win, [this](bool val) { st.sceneGroupByKind = val; refreshScene(); });
    QObject::connect(sceneNearestChk, &QCheckBox::toggled, win, [this](bool val) { st.sceneNearest = val; refreshScene(); });
    QObject::connect(sceneTree, &QTreeWidget::itemSelectionChanged, win, [this] { onSceneSelection(); });
    QObject::connect(sceneTree, &QTreeWidget::itemChanged, win, [this](QTreeWidgetItem* it, int col) { onSceneItemChanged(it, col); });
    QObject::connect(sceneTree, &QTreeWidget::itemDoubleClicked, win, [this](QTreeWidgetItem* it, int) {
        if (!it || it->data(0, Qt::UserRole).toInt() != 0) return;
        int idx = it->data(0, Qt::UserRole + 1).toInt();
        if (idx < 0 || idx >= (int)st.objects.size()) return;
        bool ok = false;
        QString cur = QString::fromStdString(st.objects[idx].id);
        QString nv = QInputDialog::getText(win, "Rename", "Object name:", QLineEdit::Normal, cur, &ok);
        if (ok && !nv.isEmpty() && nv != cur) {
            PushUndo(st);
            st.objects[idx].id = nv.toStdString();
            st.unsaved = true;
            refreshAll();
        }
    });
    QObject::connect(sceneTree, &QTreeWidget::customContextMenuRequested, win, [this](const QPoint& pos) { onSceneContextMenu(pos); });
    return w;
}

void EditorApp::refreshScene() {
    if (!sceneTree) return;
    QSignalBlocker blocker(sceneTree);
    bool prev = m_updating;
    m_updating = true;
    sceneTree->clear();
    QTreeWidgetItem* selItem = nullptr;
    auto makeSection = [&](const QString& text) -> QTreeWidgetItem* {
        auto* it = new QTreeWidgetItem(sceneTree);
        it->setText(2, text);
        it->setFlags(Qt::ItemIsEnabled);
        it->setData(0, Qt::UserRole, -1);
        it->setExpanded(true);
        return it;
    };
    auto makeLeaf = [&](QTreeWidgetItem* parent, const QString& text, int type, int idx) -> QTreeWidgetItem* {
        auto* it = new QTreeWidgetItem(parent);
        it->setText(2, text);
        it->setData(0, Qt::UserRole, type);
        it->setData(0, Qt::UserRole + 1, idx);
        return it;
    };

    int doorCnt = 0, evtCnt = 0, spwCnt = 0;
    for (const auto& o : st.objects) {
        if (o.kind == "door") doorCnt++;
        else if (o.kind == "event" || o.kind == "pickup") evtCnt++;
        else if (o.kind == "spawn") spwCnt++;
    }
    int mapDoorCnt = 0, mapEvtCnt = 0;
    for (const auto& ev : st.mapEvents) { if (ev.kind == "door") mapDoorCnt++; else mapEvtCnt++; }

    QTreeWidgetItem* secDoors = makeSection(QString("Doors and warps (%1)").arg(doorCnt + mapDoorCnt));
    for (int ei = 0; ei < (int)st.mapEvents.size(); ++ei) {
        const auto& ev = st.mapEvents[ei];
        if (ev.kind != "door") continue;
        QTreeWidgetItem* it = makeLeaf(secDoors, QString::fromStdString(ev.label), 1, ei);
        if (st.selectedEventIdx == ei) selItem = it;
    }
    for (int i = 0; i < (int)st.objects.size(); ++i) {
        if (st.objects[i].kind != "door") continue;
        QString lbl = QString("#%1 -> %2 pt %3").arg(i)
                          .arg(st.objects[i].targetMap.empty() ? "(unset)" : QString::fromStdString(st.objects[i].targetMap))
                          .arg(st.objects[i].targetPoint);
        QTreeWidgetItem* it = makeLeaf(secDoors, lbl, 0, i);
        if (st.selectedIdx == i) selItem = it;
    }
    QTreeWidgetItem* secEvts = makeSection(QString("Event triggers (%1)").arg(evtCnt + mapEvtCnt));
    for (int ei = 0; ei < (int)st.mapEvents.size(); ++ei) {
        const auto& ev = st.mapEvents[ei];
        if (ev.kind == "door") continue;
        QTreeWidgetItem* it = makeLeaf(secEvts, QString::fromStdString(ev.label), 1, ei);
        if (st.selectedEventIdx == ei) selItem = it;
    }
    for (int i = 0; i < (int)st.objects.size(); ++i) {
        if (st.objects[i].kind != "event" && st.objects[i].kind != "pickup") continue;
        QString lbl = QString::fromStdString(st.objects[i].id) + " [" + QString::fromStdString(st.objects[i].kind) + "]";
        QTreeWidgetItem* it = makeLeaf(secEvts, lbl, 0, i);
        if (st.selectedIdx == i) selItem = it;
    }
    QTreeWidgetItem* secSpawns = makeSection(QString("Spawn points (%1)").arg(spwCnt + (int)st.mapSpawns.size()));
    for (int si = 0; si < (int)st.mapSpawns.size(); ++si) {
        const auto& sp = st.mapSpawns[si];
        QString lbl = QString("%1 [%2:%3] %4").arg(QString::fromStdString(sp.chara)).arg(sp.group).arg(sp.slot).arg(QString::fromStdString(sp.difficulty));
        if (st.sceneFilter[0] && lbl.indexOf(QString::fromUtf8(st.sceneFilter)) < 0) continue;
        QTreeWidgetItem* it = makeLeaf(secSpawns, lbl, 2, si);
        if (st.selectedSpawnIdx == si) selItem = it;
    }
    for (int i = 0; i < (int)st.objects.size(); ++i) {
        if (st.objects[i].kind != "spawn") continue;
        QString lbl = QString("%1 [%2]").arg(st.objects[i].chara.empty() ? QString::fromStdString(st.objects[i].id) : QString::fromStdString(st.objects[i].chara)).arg(i);
        QTreeWidgetItem* it = makeLeaf(secSpawns, lbl, 0, i);
        if (st.selectedIdx == i) selItem = it;
    }
    QTreeWidgetItem* secPts = makeSection(QString("Map points, arrivals (%1)").arg(st.mapPoints.size()));
    for (int pi = 0; pi < (int)st.mapPoints.size(); ++pi) {
        const auto& mp = st.mapPoints[pi];
        QString ref;
        for (const auto& ev : st.mapEvents) {
            if (ev.poi == mp.idx && !ev.label.empty()) {
                ref = QString(" — %1").arg(QString::fromStdString(ev.label));
                break;
            }
        }
        if (ref.isEmpty()) ref = " (spawn / arrival)";
        QString lbl = QString("point %1%2").arg(mp.idx).arg(ref);
        QTreeWidgetItem* it = makeLeaf(secPts, lbl, 3, pi);
        if (st.selectedPointIdx == pi) selItem = it;
    }
    QTreeWidgetItem* secWorld = makeSection(QString("World objects (%1)").arg(st.worldInstances.size()));
    for (int wi = 0; wi < (int)st.worldInstances.size(); ++wi) {
        const auto& inst = st.worldInstances[wi];
        if (st.sceneFilter[0] && inst.name.find(st.sceneFilter) == std::string::npos) continue;
        QTreeWidgetItem* it = makeLeaf(secWorld, QString::fromStdString(inst.name), 4, wi);
        if (st.selectedWorldIdx == wi) selItem = it;
    }

    QTreeWidgetItem* secMod = makeSection("Mod Objects");
    auto distToCam = [&](int idx) {
        const auto& p = st.objects[idx].pos;
        float dx = p[0] - st.camPos[0], dy = p[1] - st.camPos[1], dz = p[2] - st.camPos[2];
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };
    std::vector<int> order;
    for (int i = 0; i < (int)st.objects.size(); ++i) {
        auto& obj = st.objects[i];
        if (st.activeRoomFilter >= 0 && obj.roomIdx != st.activeRoomFilter) continue;
        if (st.sceneFilter[0] && obj.id.find(st.sceneFilter) == std::string::npos &&
            obj.kind.find(st.sceneFilter) == std::string::npos) continue;
        order.push_back(i);
    }
    if (st.sceneNearest) {
        std::sort(order.begin(), order.end(), [&](int a, int b) { return distToCam(a) < distToCam(b); });
    }
    auto addObjItem = [&](QTreeWidgetItem* parent, int i) {
        const auto& obj = st.objects[i];
        auto* it = new QTreeWidgetItem(parent);
        it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        it->setCheckState(0, obj.visible ? Qt::Checked : Qt::Unchecked);
        it->setCheckState(1, obj.locked ? Qt::Checked : Qt::Unchecked);
        it->setIcon(2, KindColorIcon(obj.kind));
        QString label = (obj.kind == "door" && !obj.targetMap.empty())
            ? QString("#%1 -> %2 pt %3").arg(i).arg(QString::fromStdString(obj.targetMap)).arg(obj.targetPoint)
            : QString("#%1 %2 [%3]").arg(i).arg(QString::fromStdString(obj.id)).arg(QString::fromStdString(obj.kind));
        if (st.sceneNearest) label += QString("  (%1 m)").arg(distToCam(i), 0, 'f', 1);
        it->setText(2, label);
        it->setData(0, Qt::UserRole, 0);
        it->setData(0, Qt::UserRole + 1, i);
        if (st.selectedIdx == i || std::find(st.multiSelected.begin(), st.multiSelected.end(), i) != st.multiSelected.end()) selItem = it;
    };
    if (st.sceneGroupByKind) {
        std::map<std::string, std::vector<int>> groups;
        std::vector<std::string> groupOrder;
        for (int i : order) {
            const auto& o = st.objects[i];
            std::string key = !o.group.empty() ? ("group: " + o.group) : ("(" + o.kind + ")");
            if (groups.find(key) == groups.end()) groupOrder.push_back(key);
            groups[key].push_back(i);
        }
        for (const auto& key : groupOrder) {
            auto* g = new QTreeWidgetItem(secMod);
            g->setText(2, QString::fromStdString(key));
            g->setFlags(Qt::ItemIsEnabled);
            g->setData(0, Qt::UserRole, -1);
            g->setExpanded(true);
            for (int i : groups[key]) addObjItem(g, i);
        }
    } else {
        for (int i : order) addObjItem(secMod, i);
    }
    secMod->setExpanded(true);

    makeSection(QString("IPD Collision: walls %1, floors %2").arg(st.colWalls.size()).arg(st.colFloors.size()));
    makeSection(QString("Camera Zones: %1").arg(st.camZones.size()));

    if (selItem) {
        sceneTree->setCurrentItem(selItem);
        sceneTree->scrollToItem(selItem);
    }
    m_updating = prev;
}

void EditorApp::onSceneSelection() {
    if (m_updating || !sceneTree) return;
    auto items = sceneTree->selectedItems();
    if (items.isEmpty()) return;
    QTreeWidgetItem* it = items.first();
    int type = it->data(0, Qt::UserRole).toInt();
    int idx = it->data(0, Qt::UserRole + 1).toInt();
    if (type < 0) return;
    st.multiSelected.clear();
    if (type == 0) {
        if (idx < 0 || idx >= (int)st.objects.size()) return;
        st.selectedIdx = idx;
        st.selectedWorldIdx = st.selectedEventIdx = st.selectedSpawnIdx = st.selectedPointIdx = -1;
    } else if (type == 1) {
        if (idx < 0 || idx >= (int)st.mapEvents.size()) return;
        const auto& ev = st.mapEvents[idx];
        st.selectedEventIdx = idx;
        st.selectedIdx = st.selectedWorldIdx = st.selectedSpawnIdx = st.selectedPointIdx = -1;
        if (ev.hasPos) { st.camPos[0] = ev.x; st.camPos[1] = 5.0f; st.camPos[2] = ev.z + 7.0f; st.camPitch = -0.45f; st.camYaw = 0.0f; }
        std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Selected event: %s", ev.label.c_str());
    } else if (type == 2) {
        if (idx < 0 || idx >= (int)st.mapSpawns.size()) return;
        const auto& sp = st.mapSpawns[idx];
        st.selectedSpawnIdx = idx;
        st.selectedIdx = st.selectedWorldIdx = st.selectedEventIdx = st.selectedPointIdx = -1;
        st.camPos[0] = sp.x; st.camPos[1] = 6.0f; st.camPos[2] = sp.z + 8.0f;
        st.camPitch = -0.45f; st.camYaw = 0.0f;
    } else if (type == 3) {
        if (idx < 0 || idx >= (int)st.mapPoints.size()) return;
        const auto& mp = st.mapPoints[idx];
        st.selectedPointIdx = idx;
        st.selectedIdx = st.selectedWorldIdx = st.selectedEventIdx = st.selectedSpawnIdx = -1;
        st.camPos[0] = mp.x; st.camPos[1] = 6.0f; st.camPos[2] = mp.z + 8.0f;
        st.camPitch = -0.45f; st.camYaw = 0.0f;
    } else if (type == 4) {
        if (idx < 0 || idx >= (int)st.worldInstances.size()) return;
        const auto& inst = st.worldInstances[idx];
        st.selectedWorldIdx = idx;
        st.selectedIdx = st.selectedEventIdx = st.selectedSpawnIdx = st.selectedPointIdx = -1;
        st.camPos[0] = inst.pos[0];
        st.camPos[1] = inst.pos[1] + 5.0f;
        st.camPos[2] = inst.pos[2] + 8.0f;
        st.camPitch = -0.45f;
        st.camYaw = 0.0f;
    }
    inspectorUndoPushed = false;
    refreshInspector();
    updateStatus();
    if (viewport) viewport->update();
}

void EditorApp::onSceneItemChanged(QTreeWidgetItem* it, int col) {
    if (m_updating || !it) return;
    if (it->data(0, Qt::UserRole).toInt() != 0) return;
    int idx = it->data(0, Qt::UserRole + 1).toInt();
    if (idx < 0 || idx >= (int)st.objects.size()) return;
    if (col == 0) st.objects[idx].visible = (it->checkState(0) == Qt::Checked);
    else if (col == 1) st.objects[idx].locked = (it->checkState(1) == Qt::Checked);
    if (viewport) viewport->update();
}

void EditorApp::onSceneContextMenu(const QPoint& pos) {
    QTreeWidgetItem* it = sceneTree->itemAt(pos);
    if (!it || it->data(0, Qt::UserRole).toInt() != 0) return;
    int idx = it->data(0, Qt::UserRole + 1).toInt();
    if (idx < 0 || idx >= (int)st.objects.size()) return;
    QMenu menu(win);
    menu.addAction("Rename", win, [this, idx] {
        if (idx >= (int)st.objects.size()) return;
        bool ok = false;
        QString cur = QString::fromStdString(st.objects[idx].id);
        QString nv = QInputDialog::getText(win, "Rename", "Object name:", QLineEdit::Normal, cur, &ok);
        if (ok && !nv.isEmpty() && nv != cur) {
            PushUndo(st);
            st.objects[idx].id = nv.toStdString();
            st.unsaved = true;
            refreshAll();
        }
    });
    menu.addAction("Duplicate", win, [this, idx] {
        if (idx >= (int)st.objects.size()) return;
        PushUndo(st);
        EditorObject copy = st.objects[idx];
        copy.id += "_copy";
        copy.pos[0] += 1.0f;
        st.objects.push_back(copy);
        st.selectedIdx = (int)st.objects.size() - 1;
        st.unsaved = true;
        refreshAll();
    });
    menu.addAction("Delete", win, [this, idx] {
        if (idx >= (int)st.objects.size()) return;
        PushUndo(st);
        st.objects.erase(st.objects.begin() + idx);
        st.selectedIdx = -1;
        st.multiSelected.clear();
        st.unsaved = true;
        refreshAll();
    });
    menu.addSeparator();
    menu.addAction(st.objects[idx].visible ? "Hide" : "Show", win, [this, idx] {
        if (idx >= (int)st.objects.size()) return;
        st.objects[idx].visible = !st.objects[idx].visible;
        refreshAll();
    });
    menu.addAction(st.objects[idx].locked ? "Unlock" : "Lock", win, [this, idx] {
        if (idx >= (int)st.objects.size()) return;
        st.objects[idx].locked = !st.objects[idx].locked;
        refreshAll();
    });
    menu.exec(sceneTree->viewport()->mapToGlobal(pos));
}

// ---------------------------------------------------------------------------
// Inspector
// ---------------------------------------------------------------------------
QWidget* EditorApp::buildInspectorPanel() {
    inspectorScroll = new QScrollArea;
    inspectorScroll->setWidgetResizable(true);
    inspectorScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    inspectorBody = new QWidget;
    inspectorScroll->setWidget(inspectorBody);
    return inspectorScroll;
}

void EditorApp::refreshInspector() {
    if (!inspectorScroll) return;
    bool prev = m_updating;
    m_updating = true;
    inspectorUndoPushed = false;
    QWidget* old = inspectorScroll->takeWidget();
    if (old) old->deleteLater();
    inspectorBody = new QWidget;
    auto* form = new QFormLayout(inspectorBody);
    form->setContentsMargins(8, 8, 8, 8);
    form->setSpacing(6);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    inspectorScroll->setWidget(inspectorBody);
    if (st.selectedIdx >= 0 && st.selectedIdx < (int)st.objects.size()) {
        buildObjectInspector(form, st.selectedIdx);
    } else if (st.selectedPointIdx >= 0 && st.selectedPointIdx < (int)st.mapPoints.size()) {
        buildMapPointInspector(form, st.selectedPointIdx);
    } else if (st.selectedEventIdx >= 0 && st.selectedEventIdx < (int)st.mapEvents.size()) {
        buildEventInspector(form, st.selectedEventIdx);
    } else if (st.selectedSpawnIdx >= 0 && st.selectedSpawnIdx < (int)st.mapSpawns.size()) {
        buildSpawnInspector(form, st.selectedSpawnIdx);
    } else if (st.selectedWorldIdx >= 0 && st.selectedWorldIdx < (int)st.worldInstances.size()) {
        buildWorldInspector(form, st.selectedWorldIdx);
    } else {
        auto* lbl = new QLabel("No object selected.\nClick an object in the viewport or the Scene tree.");
        lbl->setStyleSheet("color:#8a93a3;");
        lbl->setWordWrap(true);
        form->addRow(lbl);
    }
    m_updating = prev;
}

void EditorApp::buildObjectInspector(QFormLayout* form, int idx) {
    EditorObject& obj = st.objects[idx];
    auto* header = new QLabel(QString("<b>%1</b> [%2]").arg(QString::fromStdString(obj.id).toHtmlEscaped(), QString::fromStdString(obj.kind).toHtmlEscaped()));
    form->addRow(header);

    auto* nameEdit = new QLineEdit(QString::fromStdString(obj.id));
    form->addRow("Name", nameEdit);
    QObject::connect(nameEdit, &QLineEdit::editingFinished, win, [this, idx, nameEdit] {
        if (idx < 0 || idx >= (int)st.objects.size()) return;
        std::string nv = nameEdit->text().toStdString();
        if (!nv.empty() && st.objects[idx].id != nv) {
            PushUndo(st);
            st.objects[idx].id = nv;
            st.unsaved = true;
            refreshScene();
        }
    });
    auto* visLockRow = new QWidget;
    auto* visLay = new QHBoxLayout(visLockRow);
    visLay->setContentsMargins(0, 0, 0, 0);
    auto* visChk = new QCheckBox("Visible");
    visChk->setChecked(obj.visible);
    auto* lockChk = new QCheckBox("Locked");
    lockChk->setChecked(obj.locked);
    visLay->addWidget(visChk);
    visLay->addWidget(lockChk);
    visLay->addStretch(1);
    form->addRow(visLockRow);
    QObject::connect(visChk, &QCheckBox::toggled, win, [this, idx](bool v) {
        if (m_updating || idx < 0 || idx >= (int)st.objects.size()) return;
        st.objects[idx].visible = v;
        if (viewport) viewport->update();
    });
    QObject::connect(lockChk, &QCheckBox::toggled, win, [this, idx](bool v) {
        if (m_updating || idx < 0 || idx >= (int)st.objects.size()) return;
        st.objects[idx].locked = v;
    });

    QDoubleSpinBox *px, *py, *pz, *rx, *ry, *rz, *sx, *sy, *sz;
    form->addRow("Position", makeVec3Row(inspectorBody, px, py, pz, obj.pos, 0.1));
    form->addRow("Rotation", makeVec3Row(inspectorBody, rx, ry, rz, obj.rot, 1.0));
    form->addRow("Scale", makeVec3Row(inspectorBody, sx, sy, sz, obj.scale, 0.05));
    auto applyVec = [this, idx](int field, QDoubleSpinBox* a, QDoubleSpinBox* b, QDoubleSpinBox* c) {
        if (m_updating || idx < 0 || idx >= (int)st.objects.size()) return;
        float nv[3] = { (float)a->value(), (float)b->value(), (float)c->value() };
        EditorObject& o = st.objects[idx];
        float* dst = (field == 0) ? o.pos : ((field == 1) ? o.rot : o.scale);
        float d[3] = { nv[0] - dst[0], nv[1] - dst[1], nv[2] - dst[2] };
        if (!inspectorUndoPushed) { PushUndo(st); inspectorUndoPushed = true; }
        if (field == 2) {
            float f[3] = {
                (std::fabs(dst[0]) > 1e-6f) ? nv[0] / dst[0] : 1.0f,
                (std::fabs(dst[1]) > 1e-6f) ? nv[1] / dst[1] : 1.0f,
                (std::fabs(dst[2]) > 1e-6f) ? nv[2] / dst[2] : 1.0f
            };
            for (int sidx : SelectedObjectIndices(st)) {
                if (sidx == idx) continue;
                st.objects[sidx].scale[0] *= f[0];
                st.objects[sidx].scale[1] *= f[1];
                st.objects[sidx].scale[2] *= f[2];
            }
        } else {
            for (int sidx : SelectedObjectIndices(st)) {
                if (sidx == idx) continue;
                float* od = (field == 0) ? st.objects[sidx].pos : st.objects[sidx].rot;
                od[0] += d[0]; od[1] += d[1]; od[2] += d[2];
            }
        }
        dst[0] = nv[0]; dst[1] = nv[1]; dst[2] = nv[2];
        st.unsaved = true;
        if (viewport) viewport->update();
    };
    for (QDoubleSpinBox* sp : { px, py, pz })
        QObject::connect(sp, QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [applyVec, px, py, pz](double) { applyVec(0, px, py, pz); });
    for (QDoubleSpinBox* sp : { rx, ry, rz })
        QObject::connect(sp, QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [applyVec, rx, ry, rz](double) { applyVec(1, rx, ry, rz); });
    for (QDoubleSpinBox* sp : { sx, sy, sz })
        QObject::connect(sp, QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [applyVec, sx, sy, sz](double) { applyVec(2, sx, sy, sz); });

    {
        int qx = (int)std::lround(obj.pos[0] * 4096.0f);
        int qy = (int)std::lround(-obj.pos[1] * 4096.0f);
        int qz = (int)std::lround(-obj.pos[2] * 4096.0f);
        auto* qRow = new QWidget;
        auto* qLay = new QHBoxLayout(qRow);
        qLay->setContentsMargins(0, 0, 0, 0);
        auto* qLbl = new QLabel(QString("Q12: (%1, %2, %3)").arg(qx).arg(qy).arg(qz));
        qLbl->setStyleSheet("color:#8a93a3;");
        auto* copyQ = new QPushButton("Copy Q12");
        qLay->addWidget(qLbl);
        qLay->addWidget(copyQ);
        qLay->addStretch(1);
        form->addRow(qRow);
        QObject::connect(copyQ, &QPushButton::clicked, win, [qx, qy, qz] {
            QGuiApplication::clipboard()->setText(QString("{\"x\": %1, \"y\": %2, \"z\": %3}").arg(qx).arg(qy).arg(qz));
        });
    }

    const char* acts[3] = { "enter", "action", "load" };
    auto* actCombo = new QComboBox;
    actCombo->addItems({ "enter", "action", "load" });
    int curA = (obj.activation == "action") ? 1 : (obj.activation == "load" ? 2 : 0);
    actCombo->setCurrentIndex(curA);
    form->addRow("Activation", actCombo);
    QObject::connect(actCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), win, [this, idx, actCombo](int ci) {
        if (m_updating || idx < 0 || idx >= (int)st.objects.size() || ci < 0) return;
        const char* a[3] = { "enter", "action", "load" };
        st.objects[idx].activation = a[ci];
        st.unsaved = true;
    });
    auto* onceChk = new QCheckBox("Once per playthrough");
    onceChk->setChecked(obj.once);
    form->addRow(onceChk);
    QObject::connect(onceChk, &QCheckBox::toggled, win, [this, idx](bool v) {
        if (m_updating || idx < 0 || idx >= (int)st.objects.size()) return;
        st.objects[idx].once = v;
        st.unsaved = true;
    });

    auto* flagEdit = new QLineEdit(QString::fromStdString(obj.flag));
    form->addRow("Flag", flagEdit);
    QObject::connect(flagEdit, &QLineEdit::textChanged, win, [this, idx](const QString& t) {
        if (m_updating || idx < 0 || idx >= (int)st.objects.size()) return;
        st.objects[idx].flag = t.toStdString();
        st.unsaved = true;
    });
    auto* msgEdit = new QPlainTextEdit(QString::fromStdString(obj.text));
    msgEdit->setFixedHeight(70);
    form->addRow("Message", msgEdit);
    QObject::connect(msgEdit, &QPlainTextEdit::textChanged, win, [this, idx, msgEdit] {
        if (m_updating || idx < 0 || idx >= (int)st.objects.size()) return;
        st.objects[idx].text = msgEdit->toPlainText().toStdString();
        st.unsaved = true;
    });

    auto* charaCombo = new QComboBox;
    charaCombo->setEditable(true);
    {
        QStringList names;
        for (const auto& cd : kCharaList) names << QString::fromUtf8(cd.name);
        for (int ci = 0; ci < Pc_StoryMod_CharaCount(); ++ci) {
            QString nm = QString::fromUtf8(Pc_StoryMod_CharaName(ci));
            if (!names.contains(nm, Qt::CaseInsensitive)) names << nm;
        }
        charaCombo->addItem("");
        charaCombo->addItems(names);
    }
    charaCombo->setCurrentText(QString::fromStdString(obj.chara));
    form->addRow("Chara", charaCombo);
    QObject::connect(charaCombo, &QComboBox::currentTextChanged, win, [this, idx](const QString& t) {
        if (m_updating || idx < 0 || idx >= (int)st.objects.size()) return;
        if (st.objects[idx].chara == t.toStdString()) return;
        st.objects[idx].chara = t.toStdString();
        st.unsaved = true;
        if (st.objects[idx].kind == "spawn") QTimer::singleShot(0, win, [this] { refreshInspector(); });
    });

    if (obj.kind == "spawn") {
        auto* sep = new QLabel("<b>Spawn AI / State</b>");
        form->addRow(sep);
        int defState = FindSpawnDefaultState(obj.chara);
        const SpawnStateInfo* si = FindSpawnStateInfo(obj.chara);
        int effState = (obj.spawnState >= 0) ? obj.spawnState : defState;
        auto* stateCombo = new QComboBox(inspectorBody);
        stateCombo->addItem("Default (table)", -1);
        if (si && si->count > 0) {
            for (int k = 0; k < si->count; ++k) {
                stateCombo->addItem(QString("%1 - %2").arg(si->entries[k].value).arg(QString::fromUtf8(si->entries[k].label)), si->entries[k].value);
            }
        }
        int cur = stateCombo->findData(obj.spawnState);
        stateCombo->setCurrentIndex(cur >= 0 ? cur : 0);
        form->addRow("State preset", stateCombo);
        QObject::connect(stateCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), win, [this, idx, stateCombo](int ci) {
            if (m_updating || idx < 0 || idx >= (int)st.objects.size() || ci < 0) return;
            st.objects[idx].spawnState = stateCombo->itemData(ci).toInt();
            st.unsaved = true;
            QTimer::singleShot(0, win, [this] { refreshInspector(); });
        });
        auto* stateSpin = new QSpinBox(inspectorBody);
        stateSpin->setRange(-1, 255);
        stateSpin->setValue(obj.spawnState);
        form->addRow("State", stateSpin);
        QObject::connect(stateSpin, QOverload<int>::of(&QSpinBox::valueChanged), win, [this, idx](int v) {
            if (m_updating || idx < 0 || idx >= (int)st.objects.size()) return;
            st.objects[idx].spawnState = std::max(-1, std::min(255, v));
            st.unsaved = true;
        });
        if (si && si->note) {
            auto* note = new QLabel(QString::fromUtf8(si->note));
            note->setWordWrap(true);
            note->setStyleSheet("color:#9fb0c8;");
            form->addRow(note);
        } else if (obj.chara.empty()) {
            auto* hint = new QLabel("Pick a Chara name (e.g. Incubus, SplitHead, Stalker, Groaner) to see its states.");
            hint->setWordWrap(true);
            hint->setStyleSheet("color:#8a93a3;");
            form->addRow(hint);
        } else {
            auto* hint = new QLabel(QString("No state table for '%1' - raw state value below.").arg(QString::fromStdString(obj.chara)));
            hint->setWordWrap(true);
            hint->setStyleSheet("color:#8a93a3;");
            form->addRow(hint);
        }
        if (effState >= 0) {
            const char* lbl = SpawnStateLabel(si, effState);
            auto* eff = new QLabel(lbl ? QString("Effective: %1 - %2").arg(effState).arg(QString::fromUtf8(lbl))
                                       : QString("Effective: %1 - unhandled by this chara's AI").arg(effState));
            eff->setWordWrap(true);
            eff->setStyleSheet(lbl ? "color:#8cf29a;" : "color:#f2cc73;");
            form->addRow(eff);
        }
        auto* stHint = new QLabel("-1 = chara table default. Sent as model.stateStep at spawn.");
        stHint->setWordWrap(true);
        stHint->setStyleSheet("color:#8a93a3;");
        form->addRow(stHint);
    }

    auto* itemEdit = new QLineEdit(QString::fromStdString(obj.item));
    form->addRow("Item", itemEdit);
    QObject::connect(itemEdit, &QLineEdit::textChanged, win, [this, idx](const QString& t) {
        if (m_updating || idx < 0 || idx >= (int)st.objects.size()) return;
        st.objects[idx].item = t.toStdString();
        st.unsaved = true;
        if (viewport) viewport->update();
    });
    if (obj.kind == "pickup") {
        auto* presetCombo = new QComboBox(inspectorBody);
        presetCombo->addItem("(none)", "");
        for (const char* pi : kPickupItemPresets) presetCombo->addItem(pi, pi);
        int cur = presetCombo->findData(QString::fromStdString(obj.item));
        presetCombo->setCurrentIndex(cur >= 0 ? cur : 0);
        form->addRow("Item preset", presetCombo);
        QObject::connect(presetCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), win, [this, idx, presetCombo](int ci) {
            if (m_updating || idx < 0 || idx >= (int)st.objects.size() || ci < 0) return;
            std::string v = presetCombo->itemData(ci).toString().toStdString();
            if (v.empty()) return;
            st.objects[idx].item = v;
            st.unsaved = true;
            QTimer::singleShot(0, win, [this] { refreshInspector(); });
        });
        const char* pm = PickupWorldModelName(obj.item);
        auto* propLbl = new QLabel(pm ? QString("World prop: %1").arg(QString::fromUtf8(pm))
                                      : (obj.item.empty() ? QString("No item set.") : QString("No world prop for '%1' (GIVE may still work).").arg(QString::fromStdString(obj.item))));
        propLbl->setWordWrap(true);
        propLbl->setStyleSheet(pm ? "color:#8cf29a;" : "color:#8a93a3;");
        form->addRow(propLbl);
    }

    auto* roomSpin = new QSpinBox(inspectorBody);
    roomSpin->setRange(0, 32);
    roomSpin->setValue(obj.roomIdx);
    form->addRow("Room", roomSpin);
    QObject::connect(roomSpin, QOverload<int>::of(&QSpinBox::valueChanged), win, [this, idx](int v) {
        if (m_updating || idx < 0 || idx >= (int)st.objects.size()) return;
        st.objects[idx].roomIdx = v;
        st.unsaved = true;
    });
    auto* groupEdit = new QLineEdit(QString::fromStdString(obj.group));
    form->addRow("Group", groupEdit);
    QObject::connect(groupEdit, &QLineEdit::textChanged, win, [this, idx](const QString& t) {
        if (m_updating || idx < 0 || idx >= (int)st.objects.size()) return;
        st.objects[idx].group = t.toStdString();
        st.unsaved = true;
    });

    if (obj.kind == "floor") {
        auto* slopeX = makeSpin(inspectorBody, obj.slope[0], 0.01);
        auto* slopeZ = makeSpin(inspectorBody, obj.slope[1], 0.01);
        auto* sRow = new QWidget;
        auto* sLay = new QHBoxLayout(sRow);
        sLay->setContentsMargins(0, 0, 0, 0);
        sLay->addWidget(slopeX);
        sLay->addWidget(slopeZ);
        form->addRow("Slope (x, z) per m", sRow);
        QObject::connect(slopeX, QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [this, idx](double v) {
            if (m_updating || idx < 0 || idx >= (int)st.objects.size()) return;
            st.objects[idx].slope[0] = (float)v;
            st.unsaved = true;
        });
        QObject::connect(slopeZ, QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [this, idx](double v) {
            if (m_updating || idx < 0 || idx >= (int)st.objects.size()) return;
            st.objects[idx].slope[1] = (float)v;
            st.unsaved = true;
        });
    }
    if (obj.kind == "door") {
        auto* tmEdit = new QLineEdit(QString::fromStdString(obj.targetMap));
        form->addRow("Target Map", tmEdit);
        auto* tpSpin = new QSpinBox(inspectorBody);
        tpSpin->setRange(0, 63);
        tpSpin->setValue(obj.targetPoint);
        form->addRow("Target Point", tpSpin);
        auto* arrLbl = new QLabel(obj.hasTargetPos ? QString("Arrival: %1, %2").arg(obj.targetPos[0], 0, 'f', 2).arg(obj.targetPos[2], 0, 'f', 2)
                                  : (obj.targetMap.empty() ? QString("") : QString("Arrival: target point not resolved")));
        arrLbl->setStyleSheet("color:#8a93a3;");
        form->addRow(arrLbl);
        auto applyTarget = [this, idx] {
            if (idx < 0 || idx >= (int)st.objects.size()) return;
            EditorObject& o = st.objects[idx];
            if (o.targetMap.empty()) { o.hasTargetPos = false; return; }
            float tp[3];
            if (ResolveTargetPoint(o.targetMap, o.targetPoint, tp)) {
                o.targetPos[0] = tp[0]; o.targetPos[1] = tp[1]; o.targetPos[2] = tp[2];
                o.hasTargetPos = true;
            } else {
                o.hasTargetPos = false;
            }
        };
        QObject::connect(tmEdit, &QLineEdit::textChanged, win, [this, idx, applyTarget](const QString& t) {
            if (m_updating || idx < 0 || idx >= (int)st.objects.size()) return;
            st.objects[idx].targetMap = t.toStdString();
            st.unsaved = true;
            applyTarget();
        });
        QObject::connect(tpSpin, QOverload<int>::of(&QSpinBox::valueChanged), win, [this, idx, applyTarget](int v) {
            if (m_updating || idx < 0 || idx >= (int)st.objects.size()) return;
            st.objects[idx].targetPoint = v;
            st.unsaved = true;
            applyTarget();
        });
    }
    if (obj.kind == "weather") {
        auto* wCombo = new QComboBox(inspectorBody);
        wCombo->addItems({ "none", "rain", "heavy_rain", "snow", "snow_rain" });
        int cw = wCombo->findText(QString::fromStdString(obj.weatherKind));
        wCombo->setCurrentIndex(cw >= 0 ? cw : 1);
        form->addRow("Weather", wCombo);
        QObject::connect(wCombo, &QComboBox::currentTextChanged, win, [this, idx](const QString& t) {
            if (m_updating || idx < 0 || idx >= (int)st.objects.size()) return;
            st.objects[idx].weatherKind = t.toStdString();
            st.unsaved = true;
        });
    }

    {
        auto* btnRow = new QWidget;
        auto* lay = new QGridLayout(btnRow);
        lay->setContentsMargins(0, 4, 0, 0);
        lay->setSpacing(4);
        auto addBtn = [&](int r, int c, const char* text, std::function<void()> fn) {
            auto* b = new QPushButton(text, btnRow);
            lay->addWidget(b, r, c);
            QObject::connect(b, &QPushButton::clicked, win, [fn] { fn(); });
        };
        if (!obj.chara.empty() || obj.kind == "model") {
            addBtn(0, 0, "Open in Model viewer", [this, idx] {
                if (idx < 0 || idx >= (int)st.objects.size()) return;
                const auto& o = st.objects[idx];
                if (!o.chara.empty()) {
                    for (const auto& cd : kCharaList) {
                        if (o.chara == cd.name) { withGL([&] { LoadPreviewChara(st, cd); }); break; }
                    }
                } else {
                    int fi = FindDiscAssetFileIdx(st, o.id);
                    if (fi >= 0) {
                        for (const auto& a : st.discAssets) {
                            if (a.fileIdx == fi) { withGL([&] { LoadPreviewPlm(st, a); }); break; }
                        }
                    }
                }
                refreshModelViewer();
                if (modelViewer) modelViewer->update();
            });
        }
        addBtn(1, 0, "Mirror X", [this, idx] { if (idx < (int)st.objects.size()) { PushUndo(st); st.objects[idx].pos[0] = -st.objects[idx].pos[0]; st.unsaved = true; refreshAll(); } });
        addBtn(1, 1, "Mirror Z", [this, idx] { if (idx < (int)st.objects.size()) { PushUndo(st); st.objects[idx].pos[2] = -st.objects[idx].pos[2]; st.unsaved = true; refreshAll(); } });
        addBtn(1, 2, "Drop to floor", [this] { DropSelectedToFloor(st); refreshAll(); });
        addBtn(2, 0, "Duplicate", [this, idx] {
            if (idx >= (int)st.objects.size()) return;
            PushUndo(st);
            EditorObject copy = st.objects[idx];
            copy.id += "_copy";
            copy.pos[0] += 1.0f;
            st.objects.push_back(copy);
            st.selectedIdx = (int)st.objects.size() - 1;
            st.unsaved = true;
            refreshAll();
        });
        addBtn(2, 1, "Delete", [this, idx] {
            if (idx >= (int)st.objects.size()) return;
            PushUndo(st);
            st.objects.erase(st.objects.begin() + idx);
            st.selectedIdx = -1;
            st.multiSelected.clear();
            st.unsaved = true;
            refreshAll();
        });
        form->addRow(btnRow);
    }
    if (!st.multiSelected.empty()) {
        auto* ml = new QLabel(QString("%1 selected (shift-click or drag a rectangle in the view)").arg(SelectedObjectIndices(st).size()));
        ml->setStyleSheet("color:#8a93a3;");
        ml->setWordWrap(true);
        form->addRow(ml);
    }
}

void EditorApp::buildMapPointInspector(QFormLayout* form, int idx) {
    const auto& mp = st.mapPoints[idx];
    auto* title = new QLabel(QString("<b>Map Point #%1</b>").arg(mp.idx));
    title->setStyleSheet("color:#59e0ff;");
    form->addRow(title);
    auto* sub = new QLabel("Arrival / spawn or event anchor point (referenced by index from doors, events and Lua)");
    sub->setWordWrap(true);
    sub->setStyleSheet("color:#9fb0c8;");
    form->addRow(sub);
    QString usedByInfo;
    for (int ei = 0; ei < (int)st.mapEvents.size(); ++ei) {
        const auto& ev = st.mapEvents[ei];
        if (ev.poi == mp.idx) {
            if (!usedByInfo.isEmpty()) usedByInfo += "\n";
            usedByInfo += QString("#%1 %2 [%3]").arg(ei).arg(QString::fromStdString(ev.label.empty() ? "event" : ev.label)).arg(QString::fromStdString(ev.kind));
        }
    }
    if (!usedByInfo.isEmpty()) {
        auto* usedLbl = new QLabel(usedByInfo);
        usedLbl->setWordWrap(true);
        usedLbl->setStyleSheet("color:#f2c96b;");
        form->addRow("Used by", usedLbl);
    }
    form->addRow("Index", new QLabel(QString::number(mp.idx)));
    form->addRow("Position", new QLabel(QString("%1, %2 m").arg(mp.x, 0, 'f', 4).arg(mp.z, 0, 'f', 4)));
    form->addRow("Q12", new QLabel(QString("(%1, %2)").arg((int)std::lround(mp.x * 4096.0f)).arg((int)std::lround(-mp.z * 4096.0f))));
    form->addRow("Heading", new QLabel(QString("%1/256 (%2 deg)").arg(mp.param0).arg(mp.param0 * 360.0 / 256.0, 0, 'f', 1)));
    form->addRow("Second byte", new QLabel(QString::number(mp.param1)));
    form->addRow("Paper map", new QLabel(mp.paperMap.empty() ? "-" : QString::fromStdString(mp.paperMap)));
    form->addRow("Loading screen", new QLabel(mp.loadingScreen.empty() ? "-" : QString::fromStdString(mp.loadingScreen)));
    // Which events use this point
    QStringList usedBy;
    for (int ei = 0; ei < (int)st.mapEvents.size(); ++ei) {
        if (st.mapEvents[ei].poi == idx) usedBy << QString("#%1").arg(ei);
    }
    form->addRow("Used by", new QLabel(usedBy.isEmpty() ? "-" : usedBy.join(", ")));
    int qx = (int)std::lround(mp.x * 4096.0f);
    int qz = (int)std::lround(-mp.z * 4096.0f);
    auto* row = new QWidget;
    auto* lay = new QHBoxLayout(row);
    lay->setContentsMargins(0, 4, 0, 0);
    auto* flyBtn = new QPushButton("Fly Here");
    auto* copyQ = new QPushButton("Copy Q12");
    auto* copyLua = new QPushButton("Copy as Lua");
    lay->addWidget(flyBtn);
    lay->addWidget(copyQ);
    lay->addWidget(copyLua);
    form->addRow(row);
    QObject::connect(flyBtn, &QPushButton::clicked, win, [this, idx] {
        if (idx >= (int)st.mapPoints.size()) return;
        const auto& p = st.mapPoints[idx];
        st.camPos[0] = p.x; st.camPos[1] = 6.0f; st.camPos[2] = p.z + 8.0f;
        st.camPitch = -0.45f; st.camYaw = 0.0f;
        if (viewport) viewport->update();
    });
    QObject::connect(copyQ, &QPushButton::clicked, win, [qx, qz] {
        QGuiApplication::clipboard()->setText(QString("{\"x\": %1, \"z\": %2}").arg(qx).arg(qz));
    });
    QObject::connect(copyLua, &QPushButton::clicked, win, [mp] {
        QGuiApplication::clipboard()->setText(QString("-- map point %1\nsh.set_player_pos(%2, 0.0, %3)").arg(mp.idx).arg(mp.x, 0, 'f', 2).arg(mp.z, 0, 'f', 2));
    });
}

void EditorApp::buildEventInspector(QFormLayout* form, int idx) {
    const auto& ev = st.mapEvents[idx];
    QColor col = (ev.kind == "door") ? QColor(255, 140, 26)
               : (ev.kind == "item" ? QColor(255, 217, 51)
               : (ev.handler.find("Cutscene") != std::string::npos ? QColor(255, 102, 230)
               : (ev.kind == "message" ? QColor(102, 230, 255) : QColor(179, 128, 255))));
    auto* title = new QLabel(QString("<b>%1</b>").arg(QString::fromStdString(ev.label).toHtmlEscaped()));
    title->setStyleSheet(QString("color:%1;").arg(col.name()));
    title->setWordWrap(true);
    form->addRow(title);
    auto* sub = new QLabel(QString("event of the map's data (MAP_EVENTS[%1])").arg(ev.idx));
    sub->setStyleSheet("color:#8a93a3;");
    form->addRow(sub);
    form->addRow("Name", new QLabel(QString("event_%1").arg(ev.idx)));
    if (!ev.handler.empty()) form->addRow("Handler", new QLabel(QString::fromStdString(ev.handler)));
    form->addRow("Kind", new QLabel(QString::fromStdString(ev.kind)));
    const char* shapeName = "none (always)";
    switch (ev.triggerKind) {
        case 1: shapeName = "box (AABB)"; break;
        case 2: shapeName = "facing point"; break;
        case 3: shapeName = "facing segment (OBB)"; break;
        case 4: shapeName = "oriented box (OBB)"; break;
        default: break;
    }
    form->addRow("Trigger", new QLabel(QString("%1 - %2").arg(ev.triggerType.empty() ? "-" : QString::fromStdString(ev.triggerType)).arg(shapeName)));
    const char* actName = "touch";
    if (ev.activationType == 1) actName = "exclusive";
    else if (ev.activationType == 2) actName = "button";
    else if (ev.activationType == 3) actName = "item";
    form->addRow("Activation", new QLabel(actName));
    form->addRow("Map point", new QLabel(QString::number(ev.poi)));
    if (ev.poi >= 0 && ev.poi < (int)st.mapPoints.size()) {
        const auto& mp = st.mapPoints[ev.poi];
        form->addRow("Point params", new QLabel(QString("%1, %2").arg(mp.param0).arg(mp.param1)));
    }
    form->addRow("Required flag", new QLabel(ev.reqFlag.empty() ? "-" : QString::fromStdString(ev.reqFlag)));
    form->addRow("Complete flag", new QLabel(ev.flag.empty() ? "-" : QString::fromStdString(ev.flag)));
    form->addRow("Required item", new QLabel(ev.requiredItem.empty() ? "-" : QString::fromStdString(ev.requiredItem)));
    form->addRow("Sys_state/par", new QLabel(QString("%1 / %2").arg(ev.sysState.empty() ? "-" : QString::fromStdString(ev.sysState)).arg(ev.param)));
    form->addRow("Transition", new QLabel(QString("%1  sfx pair %2  rail %3").arg(ev.flags8_13).arg(ev.sfxPair.empty() ? "-" : QString::fromStdString(ev.sfxPair)).arg(ev.cameraRail)));
    if (!ev.targetMap.empty()) form->addRow("Target map", new QLabel(QString::fromStdString(ev.targetMap)));
    if (ev.kind == "door" && ev.targetMap.empty() && ev.poi >= 0 && ev.poi < (int)st.mapPoints.size()) {
        form->addRow("Target", new QLabel(QString("map point %1").arg(ev.param)));
    }
    if (ev.hasPos) {
        int qx = (int)std::lround(ev.x * 4096.0f);
        int qz = (int)std::lround(-ev.z * 4096.0f);
        form->addRow("point", new QLabel(QString("%1, %2 m").arg(ev.x, 0, 'f', 3).arg(-ev.z, 0, 'f', 3)));
        form->addRow("Q12", new QLabel(QString("(%1, %2)").arg(qx).arg(qz)));
        auto* row = new QWidget;
        auto* lay = new QGridLayout(row);
        lay->setContentsMargins(0, 4, 0, 0);
        lay->setSpacing(4);
        auto addBtn = [&](int r, int c, const char* text, std::function<void()> fn) {
            auto* b = new QPushButton(text, row);
            lay->addWidget(b, r, c);
            QObject::connect(b, &QPushButton::clicked, win, [fn] { fn(); });
        };
        addBtn(0, 0, "events.json entry", [ev] {
            QGuiApplication::clipboard()->setText(QString(
                "{\"index\": %1, \"required_flag\": \"%2\", \"complete_flag\": \"%3\", \"trigger_type\": %4, \"activation_type\": %5, \"map_point\": %6, \"required_item\": \"%7\", \"sys_state\": \"%8\", \"param\": %9, \"transition_flags\": %10, \"sfx_pair\": \"%11\", \"camera_rail\": %12, \"target_map\": \"%13\"}")
                .arg(ev.idx).arg(QString::fromStdString(ev.reqFlag)).arg(QString::fromStdString(ev.flag))
                .arg(ev.triggerKind).arg(ev.activationType).arg(ev.poi)
                .arg(QString::fromStdString(ev.requiredItem))
                .arg(QString::fromStdString(ev.sysState)).arg(ev.param)
                .arg(ev.flags8_13).arg(QString::fromStdString(ev.sfxPair)).arg(ev.cameraRail)
                .arg(QString::fromStdString(ev.targetMap)));
        });
        addBtn(0, 1, "points.json entry", [ev, qx, qz] {
            QGuiApplication::clipboard()->setText(QString("{\"index\": %1, \"x\": %2, \"z\": %3, \"x_q12\": %4, \"z_q12\": %5}")
                .arg(ev.poi).arg(ev.x, 0, 'f', 4).arg(-ev.z, 0, 'f', 4).arg(qx).arg(qz));
        });
        addBtn(1, 0, "events.lua handler", [ev] {
            QGuiApplication::clipboard()->setText(QString("-- event_%1 (%2)\nfunction on_event_%3()\n  sh.show_message(\"%4\")\nend")
                .arg(ev.idx).arg(QString::fromStdString(ev.flag)).arg(ev.idx).arg(QString::fromStdString(ev.label)));
        });
        addBtn(1, 1, "{ x, y, z }", [ev] {
            QGuiApplication::clipboard()->setText(QString("{ %1, 0.000, %2 }").arg(ev.x, 0, 'f', 3).arg(-ev.z, 0, 'f', 3));
        });
        addBtn(1, 2, "[x, y, z]", [ev] {
            QGuiApplication::clipboard()->setText(QString("[%1, 0.000, %2]").arg(ev.x, 0, 'f', 3).arg(-ev.z, 0, 'f', 3));
        });
        addBtn(2, 0, "Fly Here", [this, idx] {
            if (idx >= (int)st.mapEvents.size()) return;
            const auto& e = st.mapEvents[idx];
            st.camPos[0] = e.x; st.camPos[1] = 5.0f; st.camPos[2] = e.z + 7.0f;
            st.camPitch = -0.45f; st.camYaw = 0.0f;
            if (viewport) viewport->update();
        });
        addBtn(2, 1, "Clone to Mod", [this, idx] {
            if (idx >= (int)st.mapEvents.size()) return;
            const auto& e = st.mapEvents[idx];
            PushUndo(st);
            EditorObject o;
            std::string base = e.handler.empty() ? "cloned_event" : e.handler;
            int nextNum = 1;
            for (bool clash = true; clash; ++nextNum) {
                std::string cand = base + "_" + std::to_string(nextNum);
                clash = false;
                for (const auto& existing : st.objects) {
                    if (existing.id == cand) { clash = true; break; }
                }
                if (!clash) { o.id = cand; break; }
            }
            o.kind = "event";
            o.pos[0] = e.x; o.pos[1] = 0.0f; o.pos[2] = e.z;
            o.scale[0] = 1.0f; o.scale[1] = 1.0f; o.scale[2] = 1.0f;
            o.roomIdx = (st.activeRoomFilter >= 0) ? st.activeRoomFilter : 0;
            o.activation = "action";
            o.flag = e.flag;
            o.text = e.handler;
            o.targetMap = e.targetMap;
            o.targetPoint = e.poi;
            st.objects.push_back(o);
            st.selectedIdx = (int)st.objects.size() - 1;
            st.multiSelected.clear();
            st.unsaved = true;
            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Cloned %s to mod", o.id.c_str());
            refreshAll();
        });
        form->addRow(row);
        auto* whereLbl = new QLabel(QString("<b>Where it is written</b><br>src/maps/%1/%1_events_data.c").arg(QString::fromStdString(st.currentMap)));
        whereLbl->setStyleSheet("color:#9fb0c8;");
        whereLbl->setWordWrap(true);
        form->addRow(whereLbl);
        QString evJson = QString(
            "{\"index\": %1, \"required_flag\": \"%2\", \"complete_flag\": \"%3\", \"trigger_type\": %4, \"activation_type\": %5, \"map_point\": %6, \"required_item\": \"%7\", \"sys_state\": \"%8\", \"param\": %9, \"transition_flags\": %10, \"sfx_pair\": \"%11\", \"camera_rail\": %12, \"target_map\": \"%13\"}")
            .arg(ev.idx).arg(QString::fromStdString(ev.reqFlag)).arg(QString::fromStdString(ev.flag))
            .arg(ev.triggerKind).arg(ev.activationType).arg(ev.poi)
            .arg(QString::fromStdString(ev.requiredItem))
            .arg(QString::fromStdString(ev.sysState)).arg(ev.param)
            .arg(ev.flags8_13).arg(QString::fromStdString(ev.sfxPair)).arg(ev.cameraRail)
            .arg(QString::fromStdString(ev.targetMap));
        auto* evBox = new QPlainTextEdit(evJson);
        evBox->setReadOnly(true);
        evBox->setMaximumHeight(82);
        evBox->setStyleSheet("font-family: Consolas, monospace; font-size: 11px; background:#14171d; color:#cbd5e1; border:1px solid #2a313d; border-radius:4px;");
        form->addRow("events.json", evBox);
        QString ptJson = QString("{\"index\": %1, \"x\": %2, \"z\": %3, \"x_q12\": %4, \"z_q12\": %5}")
            .arg(ev.poi).arg(ev.x, 0, 'f', 4).arg(-ev.z, 0, 'f', 4).arg(qx).arg(qz);
        auto* ptBox = new QPlainTextEdit(ptJson);
        ptBox->setReadOnly(true);
        ptBox->setMaximumHeight(54);
        ptBox->setStyleSheet("font-family: Consolas, monospace; font-size: 11px; background:#14171d; color:#cbd5e1; border:1px solid #2a313d; border-radius:4px;");
        form->addRow("points.json", ptBox);
    }
}

void EditorApp::buildSpawnInspector(QFormLayout* form, int idx) {
    const auto& sp = st.mapSpawns[idx];
    auto* title = new QLabel(QString("<b>%1 [%2:%3] %4</b>").arg(QString::fromStdString(sp.chara)).arg(sp.group).arg(sp.slot).arg(QString::fromStdString(sp.difficulty)));
    title->setStyleSheet("color:#fa80c7;");
    title->setWordWrap(true);
    form->addRow(title);
    auto* sub = new QLabel("spawn of the map's data (chara_spawns.h)");
    sub->setStyleSheet("color:#8a93a3;");
    form->addRow(sub);
    form->addRow("Character", new QLabel(QString::fromStdString(sp.chara)));
    form->addRow("Group/slot", new QLabel(QString("%1 / %2").arg(sp.group).arg(sp.slot)));
    form->addRow("Slot chara", new QLabel(sp.slotChara.empty() ? "-" : QString::fromStdString(sp.slotChara)));
    form->addRow("Entry state", new QLabel(QString::number(sp.entryState)));
    form->addRow("Difficulty", new QLabel(QString("%1 (difficulty_min %2)").arg(QString::fromStdString(sp.difficulty)).arg(sp.difficultyMin)));
    form->addRow("Pos", new QLabel(QString("%1, %2 m  rot %3 deg").arg(sp.x, 0, 'f', 3).arg(sp.z, 0, 'f', 3).arg(sp.rotDeg, 0, 'f', 1)));
    int qx = (int)std::lround(sp.x * 4096.0f);
    int qz = (int)std::lround(-sp.z * 4096.0f);
    form->addRow("Q12", new QLabel(QString("(%1, %2)").arg(qx).arg(qz)));
    auto* row = new QWidget;
    auto* lay = new QHBoxLayout(row);
    lay->setContentsMargins(0, 4, 0, 0);
    auto* copyLua = new QPushButton("Copy as Lua");
    auto* copyJson = new QPushButton("Copy JSON");
    lay->addWidget(copyLua);
    lay->addWidget(copyJson);
    form->addRow(row);
    QObject::connect(copyLua, &QPushButton::clicked, win, [sp, qx, qz] {
        QGuiApplication::clipboard()->setText(QString("sh.chara_spawn(\"%1\", %2, %3, %4, 0, 7) -- (%5, %6)")
            .arg(QString::fromStdString(sp.chara)).arg(sp.group).arg(qx).arg(qz).arg(sp.x, 0, 'f', 1).arg(sp.z, 0, 'f', 1));
    });
    QObject::connect(copyJson, &QPushButton::clicked, win, [sp, qx, qz] {
        QGuiApplication::clipboard()->setText(QString("{\"x\": %1, \"z\": %2, \"rot\": %3, \"chara\": \"%4\", \"x_q12\": %5, \"z_q12\": %6}")
            .arg(sp.x, 0, 'f', 2).arg(sp.z, 0, 'f', 2).arg(sp.rotDeg, 0, 'f', 1).arg(QString::fromStdString(sp.chara)).arg(qx).arg(qz));
    });
}

void EditorApp::buildWorldInspector(QFormLayout* form, int idx) {
    auto& wi = st.worldInstances[idx];
    auto* title = new QLabel(QString("<b>%1</b>").arg(QString::fromStdString(wi.name).toHtmlEscaped()));
    title->setStyleSheet("color:#73d9ff;");
    title->setWordWrap(true);
    form->addRow(title);
    auto* sub = new QLabel("World piece of the map (.IPD instance)");
    sub->setStyleSheet("color:#8a93a3;");
    form->addRow(sub);
    form->addRow("Cell", new QLabel(QString("(%1, %2)").arg(wi.cellX).arg(wi.cellZ)));
    form->addRow("Archive", new QLabel(wi.isGlobal ? "Global (*_GLB.PLM)" : "Local (.IPD LM)"));
    QDoubleSpinBox *px, *py, *pz;
    form->addRow("Position (m)", makeVec3Row(inspectorBody, px, py, pz, wi.pos, 0.1));
    auto applyWiPos = [this, idx, px, py, pz] {
        if (m_updating || idx < 0 || idx >= (int)st.worldInstances.size()) return;
        auto& w = st.worldInstances[idx];
        float nv[3] = { (float)px->value(), (float)py->value(), (float)pz->value() };
        float dx = nv[0] - w.pos[0], dy = nv[1] - w.pos[1], dz = nv[2] - w.pos[2];
        if (!inspectorUndoPushed) { PushUndo(st); inspectorUndoPushed = true; }
        for (size_t vi = w.vStart; vi < w.vEnd && vi < st.loadedMeshVerts.size(); ++vi) {
            st.loadedMeshVerts[vi].x += dx;
            st.loadedMeshVerts[vi].y += dy;
            st.loadedMeshVerts[vi].z += dz;
        }
        w.pos[0] = nv[0]; w.pos[1] = nv[1]; w.pos[2] = nv[2];
        w.minB[0] += dx; w.maxB[0] += dx;
        w.minB[1] += dy; w.maxB[1] += dy;
        w.minB[2] += dz; w.maxB[2] += dz;
        st.unsaved = true;
        if (viewport) viewport->update();
    };
    for (QDoubleSpinBox* sp : { px, py, pz })
        QObject::connect(sp, QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [applyWiPos](double) { applyWiPos(); });
    int qx = (int)std::lround(wi.pos[0] * 4096.0f);
    int qy = (int)std::lround(-wi.pos[1] * 4096.0f);
    int qz = (int)std::lround(-wi.pos[2] * 4096.0f);
    form->addRow("Q12", new QLabel(QString("(%1, %2, %3)").arg(qx).arg(qy).arg(qz)));
    auto* row = new QWidget;
    auto* lay = new QHBoxLayout(row);
    lay->setContentsMargins(0, 4, 0, 0);
    auto* copyQ = new QPushButton("Copy Q12");
    auto* copyLua = new QPushButton("Copy as Lua");
    bool isHidden = false;
    for (const auto& o : st.objects) {
        if (o.kind == "hidden" && o.id == wi.name) { isHidden = true; break; }
    }
    auto* hideBtn = new QPushButton(isHidden ? "Show piece" : "Hide piece");
    lay->addWidget(copyQ);
    lay->addWidget(copyLua);
    lay->addWidget(hideBtn);
    form->addRow(row);
    QObject::connect(copyQ, &QPushButton::clicked, win, [qx, qy, qz] {
        QGuiApplication::clipboard()->setText(QString("{\"x\": %1, \"y\": %2, \"z\": %3}").arg(qx).arg(qy).arg(qz));
    });
    QObject::connect(copyLua, &QPushButton::clicked, win, [wi] {
        QGuiApplication::clipboard()->setText(QString("-- %1\nsh.set_player_pos(%2, %3, %4)")
            .arg(QString::fromStdString(wi.name)).arg(wi.pos[0], 0, 'f', 2).arg(wi.pos[1], 0, 'f', 2).arg(wi.pos[2], 0, 'f', 2));
    });
    QObject::connect(hideBtn, &QPushButton::clicked, win, [this, idx, isHidden] {
        if (idx < 0 || idx >= (int)st.worldInstances.size()) return;
        const auto& w = st.worldInstances[idx];
        PushUndo(st);
        if (!isHidden) {
            EditorObject ho;
            ho.id = w.name;
            ho.kind = "hidden";
            ho.pos[0] = w.pos[0]; ho.pos[1] = w.pos[1]; ho.pos[2] = w.pos[2];
            st.objects.push_back(ho);
            st.unsaved = true;
            std::snprintf(st.statusMsg, sizeof(st.statusMsg), "Hid %s", w.name.c_str());
        } else {
            for (int oi = (int)st.objects.size() - 1; oi >= 0; --oi) {
                if (st.objects[oi].kind == "hidden" && st.objects[oi].id == w.name)
                    st.objects.erase(st.objects.begin() + oi);
            }
            st.unsaved = true;
        }
        refreshAll();
    });
}

// ---------------------------------------------------------------------------
// Models browser
// ---------------------------------------------------------------------------
QWidget* EditorApp::buildModelsPanel() {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(6, 6, 6, 6);
    v->setSpacing(4);
    modelsInfoLabel = new QLabel(w);
    modelsInfoLabel->setStyleSheet("color:#9fb0c8;");
    v->addWidget(modelsInfoLabel);
    auto* loadBtn = new QPushButton("Load Full Map (.IPD)", w);
    v->addWidget(loadBtn);
    modelsFilterEdit = new QLineEdit(w);
    modelsFilterEdit->setPlaceholderText("Search (e.g. THR, KATANA, .IPD)...");
    modelsFilterEdit->setClearButtonEnabled(true);
    v->addWidget(modelsFilterEdit);
    modelsList = new QListWidget(w);
    v->addWidget(modelsList, 1);
    QObject::connect(loadBtn, &QPushButton::clicked, win, [this] {
        withGL([&] { LoadFullMap(st, GetMapIpdPrefix(st.currentMap)); });
        refreshAll();
    });
    QObject::connect(modelsFilterEdit, &QLineEdit::textChanged, win, [this](const QString& t) {
        if (m_updating) return;
        std::snprintf(st.modelsFilter, sizeof(st.modelsFilter), "%s", t.toUtf8().constData());
        refreshModels();
    });
    QObject::connect(modelsList, &QListWidget::itemClicked, win, [this](QListWidgetItem* it) {
        if (!it) return;
        int ai = it->data(Qt::UserRole).toInt();
        if (ai < 0 || ai >= (int)st.discAssets.size()) return;
        const auto a = st.discAssets[ai];
        if (a.name.size() >= 4 && (a.name.substr(a.name.size() - 4) == ".PLM" || a.name.substr(a.name.size() - 4) == ".IPD")) {
            withGL([&] { LoadPreviewPlm(st, a); });
            refreshModelViewer();
            if (modelViewer) modelViewer->update();
        } else if (a.name.size() >= 4 && a.name.substr(a.name.size() - 4) == ".TIM") {
            withGL([&] { LoadTIMTextureFromDisc(st, a); });
            refreshTextures();
        }
        updateStatus();
    });
    return w;
}

void EditorApp::refreshModels() {
    if (!modelsList) return;
    QSignalBlocker b(modelsList);
    bool prev = m_updating;
    m_updating = true;
    if (modelsInfoLabel) modelsInfoLabel->setText(QString("Map: %1").arg(QString::fromStdString(st.currentMap)));
    modelsList->clear();
    for (int i = 0; i < (int)st.discAssets.size(); ++i) {
        const auto& a = st.discAssets[i];
        if (st.modelsFilter[0] && a.name.find(st.modelsFilter) == std::string::npos) continue;
        QString label = QString("%1 (%2 KB)").arg(QString::fromStdString(a.name)).arg(a.sizeBytes / 1024);
        auto* it = new QListWidgetItem(label);
        it->setData(Qt::UserRole, i);
        modelsList->addItem(it);
        if (st.previewTexName == a.name || (!st.mvIsChara && st.mvAssetName == a.name)) modelsList->setCurrentItem(it);
    }
    m_updating = prev;
}

// ---------------------------------------------------------------------------
// Mesh panel
// ---------------------------------------------------------------------------
void EditorApp::doMeshOp(const char* op) {
    std::string res = DoMeshOp(st, op);
    setStatus(res);
    refreshAll();
}

void EditorApp::addMeshQuad(float x0, float y0, float z0, float x1, float y1, float z1,
                            float x2, float y2, float z2, float x3, float y3, float z3) {
    u32 b = (u32)st.loadedMeshVerts.size();
    st.loadedMeshVerts.push_back({x0, y0, z0});
    st.loadedMeshVerts.push_back({x1, y1, z1});
    st.loadedMeshVerts.push_back({x2, y2, z2});
    st.loadedMeshVerts.push_back({x3, y3, z3});
    st.loadedMeshTris.push_back({b, b + 1, b + 2, 0, 0, 1, 0, 1, 1, st.previewTex});
    st.loadedMeshTris.push_back({b, b + 2, b + 3, 0, 0, 1, 1, 0, 1, st.previewTex});
}

QWidget* EditorApp::buildMeshPanel() {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(6, 6, 6, 6);
    v->setSpacing(4);
    meshInfoLabel = new QLabel(w);
    meshInfoLabel->setWordWrap(true);
    v->addWidget(meshInfoLabel);
    auto* row1 = new QHBoxLayout();
    auto* scanBtn = new QPushButton("Scan meshes", w);
    newMeshNameEdit = new QLineEdit(w);
    newMeshNameEdit->setText(st.newMeshNameBuf);
    newMeshNameEdit->setFixedWidth(110);
    auto* newBtn = new QPushButton("New mesh", w);
    auto* saveBtn = new QPushButton("Save mesh", w);
    auto* placeBtn = new QPushButton("Place in world", w);
    row1->addWidget(scanBtn);
    row1->addWidget(newMeshNameEdit);
    row1->addWidget(newBtn);
    row1->addWidget(saveBtn);
    row1->addWidget(placeBtn);
    v->addLayout(row1);
    auto* row2 = new QHBoxLayout();
    row2->addWidget(new QLabel("Edit mesh", w));
    editMeshCombo = new QComboBox(w);
    row2->addWidget(editMeshCombo, 1);
    v->addLayout(row2);
    v->addWidget(new QLabel("Add 3D Primitive (uses preview .TIM):", w));
    auto* row3 = new QHBoxLayout();
    auto* quadBtn = new QPushButton("+ Quad", w);
    auto* boxBtn = new QPushButton("+ Box", w);
    auto* stairsBtn = new QPushButton("+ Stairs", w);
    auto* stripBtn = new QPushButton("+ Wall Strip", w);
    row3->addWidget(quadBtn); row3->addWidget(boxBtn); row3->addWidget(stairsBtn); row3->addWidget(stripBtn);
    v->addLayout(row3);
    auto* row4 = new QHBoxLayout();
    auto* impGlbBtn = new QPushButton("Import GLB", w);
    auto* impObjBtn = new QPushButton("Import OBJ", w);
    auto* expObjBtn = new QPushButton("Export OBJ", w);
    row4->addWidget(impGlbBtn); row4->addWidget(impObjBtn); row4->addWidget(expObjBtn);
    v->addLayout(row4);
    auto* row5 = new QHBoxLayout();
    auto* shiftUvBtn = new QPushButton("Shift UV +0.1", w);
    auto* raiseBtn = new QPushButton("Raise +0.2m", w);
    auto* lowerBtn = new QPushButton("Lower -0.2m", w);
    row5->addWidget(shiftUvBtn); row5->addWidget(raiseBtn); row5->addWidget(lowerBtn);
    v->addLayout(row5);
    auto* rowVert = new QHBoxLayout();
    rowVert->addWidget(new QLabel("Vertex Pos", w));
    for (int i = 0; i < 3; ++i) {
        vertSpins[i] = makeSpin(w, 0.0, 0.05);
        rowVert->addWidget(vertSpins[i]);
        QObject::connect(vertSpins[i], QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [this](double) {
            if (m_updating) return;
            if (st.selectedVertIdx < 0 || st.selectedVertIdx >= (int)st.loadedMeshVerts.size()) return;
            if (!inspectorUndoPushed) { PushUndo(st); inspectorUndoPushed = true; }
            auto& sv = st.loadedMeshVerts[st.selectedVertIdx];
            sv.x = (float)vertSpins[0]->value();
            sv.y = (float)vertSpins[1]->value();
            sv.z = (float)vertSpins[2]->value();
            st.unsaved = true;
            if (viewport) viewport->update();
        });
    }
    v->addLayout(rowVert);
    auto* rowFace = new QHBoxLayout();
    auto* selAllBtn = new QPushButton("Select All Faces", w);
    auto* selNoneBtn = new QPushButton("Select None", w);
    selectedFaceLabel = new QLabel(w);
    selectedFaceLabel->setStyleSheet("color:#8a93a3;");
    rowFace->addWidget(selAllBtn); rowFace->addWidget(selNoneBtn); rowFace->addWidget(selectedFaceLabel, 1);
    v->addLayout(rowFace);
    auto* faceOps = new QGridLayout();
    auto addFaceBtn = [&](int r, int c, const char* text, std::function<void()> fn) {
        auto* b = new QPushButton(text, w);
        faceOps->addWidget(b, r, c);
        QObject::connect(b, &QPushButton::clicked, win, [fn] { fn(); });
    };
    addFaceBtn(0, 0, "Paint Selected Face(s)", [this] {
        if (st.previewTex == 0 || st.selectedTriIdx < 0 || st.selectedTriIdx >= (int)st.loadedMeshTris.size()) return;
        PushUndo(st);
        std::vector<int> faces = SelectedFaceIndices(st);
        for (int fi : faces) if (fi >= 0 && fi < (int)st.loadedMeshTris.size()) st.loadedMeshTris[fi].texId = st.previewTex;
        setStatus("Painted " + std::to_string(faces.size()) + " face(s) with " + st.previewTexName);
        refreshAll();
    });
    addFaceBtn(0, 1, "Extrude", [this] {
        std::vector<int> faces = SelectedFaceIndices(st);
        if (faces.empty()) { setStatus("no face selected"); return; }
        PushUndo(st);
        std::sort(faces.begin(), faces.end(), std::greater<int>());
        for (int fi : faces) {
            if (fi < 0 || fi >= (int)st.loadedMeshTris.size()) continue;
            EditorState::MeshTri orig = st.loadedMeshTris[fi];
            auto a = st.loadedMeshVerts[orig.i0];
            auto b = st.loadedMeshVerts[orig.i1];
            auto c = st.loadedMeshVerts[orig.i2];
            float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
            float vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
            float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
            float nl = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (nl > 1e-5f) { nx /= nl; ny /= nl; nz /= nl; } else { nx = 0; ny = 1; nz = 0; }
            float dist = 0.5f;
            u32 na = (u32)st.loadedMeshVerts.size();
            st.loadedMeshVerts.push_back({a.x + nx * dist, a.y + ny * dist, a.z + nz * dist});
            st.loadedMeshVerts.push_back({b.x + nx * dist, b.y + ny * dist, b.z + nz * dist});
            st.loadedMeshVerts.push_back({c.x + nx * dist, c.y + ny * dist, c.z + nz * dist});
            u32 nb = na + 1, nc = na + 2;
            st.loadedMeshTris[fi] = {na, nb, nc, orig.u0, orig.v0, orig.u1, orig.v1, orig.u2, orig.v2, orig.texId};
            auto addSide = [&](u32 p0, u32 p1, u32 q1, u32 q0) {
                st.loadedMeshTris.push_back({p0, p1, q1, 0, 0, 1, 0, 1, 1, orig.texId});
                st.loadedMeshTris.push_back({p0, q1, q0, 0, 0, 1, 1, 0, 1, orig.texId});
            };
            addSide(orig.i0, orig.i1, nb, na);
            addSide(orig.i1, orig.i2, nc, nb);
            addSide(orig.i2, orig.i0, na, nc);
        }
        st.unsaved = true;
        setStatus("Extruded " + std::to_string(faces.size()) + " face(s) by 0.5m.");
        refreshAll();
    });
    addFaceBtn(0, 2, "Knife (Split)", [this] {
        if (st.selectedTriIdx < 0 || st.selectedTriIdx >= (int)st.loadedMeshTris.size()) return;
        PushUndo(st);
        EditorState::MeshTri orig = st.loadedMeshTris[st.selectedTriIdx];
        auto a = st.loadedMeshVerts[orig.i0];
        auto b = st.loadedMeshVerts[orig.i1];
        auto c = st.loadedMeshVerts[orig.i2];
        u32 m = (u32)st.loadedMeshVerts.size();
        st.loadedMeshVerts.push_back({(a.x + b.x + c.x) / 3.0f, (a.y + b.y + c.y) / 3.0f, (a.z + b.z + c.z) / 3.0f});
        float mu = (orig.u0 + orig.u1 + orig.u2) / 3.0f, mv = (orig.v0 + orig.v1 + orig.v2) / 3.0f;
        st.loadedMeshTris[st.selectedTriIdx] = {orig.i0, orig.i1, m, orig.u0, orig.v0, orig.u1, orig.v1, mu, mv, orig.texId};
        st.loadedMeshTris.push_back({orig.i1, orig.i2, m, orig.u1, orig.v1, orig.u2, orig.v2, mu, mv, orig.texId});
        st.loadedMeshTris.push_back({orig.i2, orig.i0, m, orig.u2, orig.v2, orig.u0, orig.v0, mu, mv, orig.texId});
        st.unsaved = true;
        setStatus("Split face into 3 triangles.");
        refreshAll();
    });
    addFaceBtn(1, 0, "Flip", [this] { doMeshOp("flip"); });
    addFaceBtn(1, 1, "Delete Face(s)", [this] { doMeshOp("delete"); });
    addFaceBtn(1, 2, "Duplicate Faces", [this] { doMeshOp("duplicate"); });
    addFaceBtn(2, 0, "Split Longest Edge", [this] {
        if (st.selectedTriIdx < 0 || st.selectedTriIdx >= (int)st.loadedMeshTris.size()) return;
        PushUndo(st);
        EditorState::MeshTri tr = st.loadedMeshTris[st.selectedTriIdx];
        auto d2 = [&](u32 a, u32 b) {
            const auto& va = st.loadedMeshVerts[a];
            const auto& vb = st.loadedMeshVerts[b];
            float dx = va.x - vb.x, dy = va.y - vb.y, dz = va.z - vb.z;
            return dx * dx + dy * dy + dz * dz;
        };
        u32 ea = tr.i0, eb = tr.i1;
        float best = d2(tr.i0, tr.i1);
        if (d2(tr.i1, tr.i2) > best) { best = d2(tr.i1, tr.i2); ea = tr.i1; eb = tr.i2; }
        if (d2(tr.i2, tr.i0) > best) { best = d2(tr.i2, tr.i0); ea = tr.i2; eb = tr.i0; }
        const auto& va = st.loadedMeshVerts[ea];
        const auto& vb = st.loadedMeshVerts[eb];
        u32 m = (u32)st.loadedMeshVerts.size();
        st.loadedMeshVerts.push_back({(va.x + vb.x) * 0.5f, (va.y + vb.y) * 0.5f, (va.z + vb.z) * 0.5f});
        int splitCount = 0;
        size_t n = st.loadedMeshTris.size();
        for (size_t ti = 0; ti < n; ++ti) {
            EditorState::MeshTri t = st.loadedMeshTris[ti];
            u32 p[3] = { t.i0, t.i1, t.i2 };
            int ia = -1, ib = -1;
            for (int k = 0; k < 3; ++k) {
                if (p[k] == ea) ia = k;
                if (p[k] == eb) ib = k;
            }
            if (ia < 0 || ib < 0) continue;
            int ic = 3 - ia - ib;
            bool forward = ((ia + 1) % 3 == ib);
            int kA = forward ? ia : ib;
            int kB = forward ? ib : ia;
            float uv[3][2] = { {t.u0, t.v0}, {t.u1, t.v1}, {t.u2, t.v2} };
            float um = (uv[kA][0] + uv[kB][0]) * 0.5f;
            float vm = (uv[kA][1] + uv[kB][1]) * 0.5f;
            st.loadedMeshTris[ti] = { p[kA], m, p[ic], uv[kA][0], uv[kA][1], um, vm, uv[ic][0], uv[ic][1], t.texId };
            st.loadedMeshTris.push_back({ m, p[kB], p[ic], um, vm, uv[kB][0], uv[kB][1], uv[ic][0], uv[ic][1], t.texId });
            splitCount++;
        }
        st.unsaved = true;
        setStatus("Split edge: " + std::to_string(splitCount) + " triangle(s) cut");
        refreshAll();
    });
    addFaceBtn(2, 1, "Separate Faces", [this] {
        if (st.openModMesh < 0 || st.openModMesh >= (int)st.modMeshes.size()) return;
        std::vector<int> faces = SelectedFaceIndices(st);
        if (faces.empty()) return;
        PushUndo(st);
        std::string baseName = st.modMeshes[st.openModMesh].name;
        std::string newName;
        for (int n = 1; ; ++n) {
            newName = baseName + "_part_" + std::to_string(n);
            bool exists = false;
            for (const auto& mm : st.modMeshes) if (mm.name == newName) { exists = true; break; }
            if (!exists) break;
        }
        EditorState::ModMesh part;
        part.name = newName;
        std::unordered_map<u32, u32> remap;
        for (int fi : faces) {
            if (fi < 0 || fi >= (int)st.loadedMeshTris.size()) continue;
            const auto& t = st.loadedMeshTris[fi];
            u32 src[3] = { t.i0, t.i1, t.i2 };
            u32 dst[3];
            for (int k = 0; k < 3; ++k) {
                auto it = remap.find(src[k]);
                if (it == remap.end()) {
                    u32 ni = (u32)part.verts.size();
                    part.verts.push_back(st.loadedMeshVerts[src[k]]);
                    remap[src[k]] = ni;
                    dst[k] = ni;
                } else {
                    dst[k] = it->second;
                }
            }
            part.tris.push_back({ dst[0], dst[1], dst[2], t.u0, t.v0, t.u1, t.v1, t.u2, t.v2, t.texId });
        }
        if (!part.tris.empty()) {
            SaveModMesh(st, part);
            st.modMeshes.push_back(part);
            std::sort(faces.begin(), faces.end(), std::greater<int>());
            for (int fi : faces) if (fi >= 0 && fi < (int)st.loadedMeshTris.size()) st.loadedMeshTris.erase(st.loadedMeshTris.begin() + fi);
            st.selectedTriIdx = -1;
            st.selectedFaces.clear();
            EditorObject mo;
            mo.id = newName;
            mo.kind = "mesh";
            st.objects.push_back(mo);
            st.unsaved = true;
            setStatus("Separated " + std::to_string(part.tris.size()) + " face(s) into mesh '" + newName + "'");
            refreshAll();
        }
    });
    addFaceBtn(2, 2, "Subdivide Face(s)", [this] { doMeshOp("subdivide"); });
    addFaceBtn(3, 0, "Weld 1mm", [this] { doMeshOp("weld"); });
    addFaceBtn(3, 1, "Mirror mesh X", [this] { doMeshOp("mirror_x"); });
    addFaceBtn(3, 2, "Mirror mesh Y", [this] { doMeshOp("mirror_y"); });
    addFaceBtn(4, 0, "Mirror mesh Z", [this] { doMeshOp("mirror_z"); });
    addFaceBtn(4, 1, "Clear Mesh", [this] {
        PushUndo(st);
        st.loadedMeshVerts.clear();
        st.loadedMeshTris.clear();
        st.loadedMeshName.clear();
        refreshAll();
    });
    v->addLayout(faceOps);
    v->addStretch(1);

    QObject::connect(scanBtn, &QPushButton::clicked, win, [this] { ScanModMeshes(st); refreshAll(); });
    QObject::connect(newMeshNameEdit, &QLineEdit::textChanged, win, [this](const QString& t) {
        if (m_updating) return;
        std::snprintf(st.newMeshNameBuf, sizeof(st.newMeshNameBuf), "%s", t.toUtf8().constData());
    });
    QObject::connect(newBtn, &QPushButton::clicked, win, [this] {
        std::string nm = st.newMeshNameBuf;
        if (nm.empty()) return;
        EditorState::ModMesh m;
        m.name = nm;
        SaveModMesh(st, m);
        ScanModMeshes(st);
        int idx = -1;
        for (int i = 0; i < (int)st.modMeshes.size(); ++i) if (st.modMeshes[i].name == nm) { idx = i; break; }
        if (idx >= 0) {
            st.loadedMeshVerts.clear();
            st.loadedMeshTris.clear();
            st.loadedMeshName = nm;
            st.openModMesh = idx;
            st.unsaved = true;
            setStatus("New mesh '" + nm + "'");
            refreshAll();
        }
    });
    QObject::connect(saveBtn, &QPushButton::clicked, win, [this] {
        if (st.openModMesh < 0 || st.openModMesh >= (int)st.modMeshes.size()) return;
        if (SaveOpenModMesh(st)) setStatus("Saved mesh '" + st.modMeshes[st.openModMesh].name + "'");
    });
    QObject::connect(placeBtn, &QPushButton::clicked, win, [this] {
        if (st.openModMesh < 0 || st.openModMesh >= (int)st.modMeshes.size()) return;
        PushUndo(st);
        EditorObject mo;
        mo.id = st.modMeshes[st.openModMesh].name;
        mo.kind = "mesh";
        mo.pos[0] = mo.pos[1] = mo.pos[2] = 0.0f;
        st.objects.push_back(mo);
        st.selectedIdx = (int)st.objects.size() - 1;
        st.unsaved = true;
        setStatus("Placed mesh '" + mo.id + "' in the world");
        refreshAll();
    });
    QObject::connect(editMeshCombo, QOverload<int>::of(&QComboBox::activated), win, [this](int ci) {
        if (m_updating || ci < 0) return;
        int midx = editMeshCombo->itemData(ci).toInt();
        if (midx < 0) {
            st.openModMesh = -1;
            withGL([&] { LoadFullMap(st, GetMapIpdPrefix(st.currentMap)); });
        } else if (midx < (int)st.modMeshes.size()) {
            OpenModMesh(st, midx);
        }
        refreshAll();
    });
    QObject::connect(quadBtn, &QPushButton::clicked, win, [this] {
        PushUndo(st);
        float cx = st.camPos[0], cy = 0.05f, cz = st.camPos[2];
        addMeshQuad(cx - 2, cy, cz - 2, cx + 2, cy, cz - 2, cx + 2, cy, cz + 2, cx - 2, cy, cz + 2);
        st.unsaved = true;
        refreshAll();
    });
    QObject::connect(boxBtn, &QPushButton::clicked, win, [this] {
        PushUndo(st);
        float cx = st.camPos[0], cy = 0.0f, cz = st.camPos[2], s = 1.0f;
        addMeshQuad(cx - s, cy, cz + s, cx + s, cy, cz + s, cx + s, cy + 2 * s, cz + s, cx - s, cy + 2 * s, cz + s);
        addMeshQuad(cx + s, cy, cz - s, cx - s, cy, cz - s, cx - s, cy + 2 * s, cz - s, cx + s, cy + 2 * s, cz - s);
        addMeshQuad(cx - s, cy, cz - s, cx - s, cy, cz + s, cx - s, cy + 2 * s, cz + s, cx - s, cy + 2 * s, cz - s);
        addMeshQuad(cx + s, cy, cz + s, cx + s, cy, cz - s, cx + s, cy + 2 * s, cz - s, cx + s, cy + 2 * s, cz + s);
        addMeshQuad(cx - s, cy + 2 * s, cz + s, cx + s, cy + 2 * s, cz + s, cx + s, cy + 2 * s, cz - s, cx - s, cy + 2 * s, cz - s);
        st.unsaved = true;
        refreshAll();
    });
    QObject::connect(stairsBtn, &QPushButton::clicked, win, [this] {
        PushUndo(st);
        float cx = st.camPos[0], cy = 0.0f, cz = st.camPos[2];
        for (int i = 0; i < 6; ++i) {
            float y0 = cy + i * 0.25f, y1 = y0 + 0.25f;
            float z0 = cz + i * 0.4f, z1 = z0 + 0.4f;
            addMeshQuad(cx - 1.5f, y1, z0, cx + 1.5f, y1, z0, cx + 1.5f, y1, z1, cx - 1.5f, y1, z1);
            addMeshQuad(cx - 1.5f, y0, z0, cx + 1.5f, y0, z0, cx + 1.5f, y1, z0, cx - 1.5f, y1, z0);
        }
        st.unsaved = true;
        refreshAll();
    });
    QObject::connect(stripBtn, &QPushButton::clicked, win, [this] {
        PushUndo(st);
        float cx = st.camPos[0], cy = 0.0f, cz = st.camPos[2];
        addMeshQuad(cx - 3, cy, cz, cx + 3, cy, cz, cx + 3, cy + 3, cz, cx - 3, cy + 3, cz);
        st.unsaved = true;
        refreshAll();
    });
    QObject::connect(impGlbBtn, &QPushButton::clicked, win, [this] {
        PushUndo(st);
        fs::path inGlb = fs::path("mods") / st.currentMod / "maps" / st.currentMap / "import_model.glb";
        cgltf_options opts{};
        cgltf_data* gdata = nullptr;
        if (cgltf_parse_file(&opts, inGlb.string().c_str(), &gdata) == cgltf_result_success &&
            cgltf_load_buffers(&opts, gdata, inGlb.string().c_str()) == cgltf_result_success) {
            int addedV = 0, addedT = 0;
            for (cgltf_size mi = 0; mi < gdata->meshes_count; ++mi) {
                const cgltf_mesh& mesh = gdata->meshes[mi];
                for (cgltf_size pi = 0; pi < mesh.primitives_count; ++pi) {
                    const cgltf_primitive& prim = mesh.primitives[pi];
                    const cgltf_accessor* posAcc = nullptr;
                    for (cgltf_size ai = 0; ai < prim.attributes_count; ++ai) {
                        if (prim.attributes[ai].type == cgltf_attribute_type_position) {
                            posAcc = prim.attributes[ai].data;
                            break;
                        }
                    }
                    if (!posAcc || !prim.indices) continue;
                    u32 baseV = (u32)st.loadedMeshVerts.size();
                    for (cgltf_size vi = 0; vi < posAcc->count; ++vi) {
                        float xyz[3] = {0, 0, 0};
                        cgltf_accessor_read_float(posAcc, vi, xyz, 3);
                        st.loadedMeshVerts.push_back({xyz[0] + st.camPos[0], xyz[1], xyz[2] + st.camPos[2]});
                        addedV++;
                    }
                    for (cgltf_size ii = 0; ii + 2 < prim.indices->count; ii += 3) {
                        u32 i0 = (u32)cgltf_accessor_read_index(prim.indices, ii + 0);
                        u32 i1 = (u32)cgltf_accessor_read_index(prim.indices, ii + 1);
                        u32 i2 = (u32)cgltf_accessor_read_index(prim.indices, ii + 2);
                        st.loadedMeshTris.push_back({baseV + i0, baseV + i1, baseV + i2, 0, 0, 1, 0, 1, 1, st.previewTex});
                        addedT++;
                    }
                }
            }
            cgltf_free(gdata);
            setStatus("Imported GLB: " + std::to_string(addedV) + " verts, " + std::to_string(addedT) + " tris.");
            refreshAll();
        } else {
            if (gdata) cgltf_free(gdata);
            setStatus("Put GLB at " + inGlb.string());
        }
    });
    QObject::connect(impObjBtn, &QPushButton::clicked, win, [this] {
        PushUndo(st);
        fs::path inObj = fs::path("mods") / st.currentMod / "maps" / st.currentMap / "import_mesh.obj";
        FILE* f = std::fopen(inObj.string().c_str(), "rb");
        if (f) {
            u32 baseV = (u32)st.loadedMeshVerts.size();
            char line[512];
            int addedV = 0, addedT = 0;
            while (std::fgets(line, sizeof(line), f)) {
                if (line[0] == 'v' && line[1] == ' ') {
                    float x = 0, y = 0, z = 0;
                    if (std::sscanf(line + 2, "%f %f %f", &x, &y, &z) == 3) {
                        st.loadedMeshVerts.push_back({x + st.camPos[0], y, z + st.camPos[2]});
                        addedV++;
                    }
                } else if (line[0] == 'f' && line[1] == ' ') {
                    unsigned a = 0, b = 0, c = 0;
                    if (std::sscanf(line + 2, "%u %u %u", &a, &b, &c) == 3 && a > 0 && b > 0 && c > 0) {
                        st.loadedMeshTris.push_back({baseV + a - 1, baseV + b - 1, baseV + c - 1, 0, 0, 1, 0, 1, 1, st.previewTex});
                        addedT++;
                    }
                }
            }
            std::fclose(f);
            setStatus("Imported " + std::to_string(addedV) + " verts, " + std::to_string(addedT) + " tris from import_mesh.obj");
            refreshAll();
        } else {
            setStatus("Put OBJ at " + inObj.string());
        }
    });
    QObject::connect(expObjBtn, &QPushButton::clicked, win, [this] {
        std::error_code ec;
        fs::path dir = fs::path("mods") / st.currentMod / "maps" / st.currentMap;
        fs::create_directories(dir, ec);
        fs::path outObj = dir / "exported_mesh.obj";
        FILE* f = std::fopen(outObj.string().c_str(), "wb");
        if (f) {
            for (const auto& vtx : st.loadedMeshVerts) std::fprintf(f, "v %.4f %.4f %.4f\n", vtx.x, vtx.y, vtx.z);
            for (const auto& t : st.loadedMeshTris)  std::fprintf(f, "f %u %u %u\n", t.i0 + 1, t.i1 + 1, t.i2 + 1);
            std::fclose(f);
            setStatus("Exported " + outObj.string());
        }
    });
    QObject::connect(shiftUvBtn, &QPushButton::clicked, win, [this] {
        PushUndo(st);
        for (auto& t : st.loadedMeshTris) { t.u0 += 0.1f; t.u1 += 0.1f; t.u2 += 0.1f; }
        setStatus("Shifted UVs +0.1");
        refreshAll();
    });
    QObject::connect(raiseBtn, &QPushButton::clicked, win, [this] {
        PushUndo(st);
        for (auto& vtx : st.loadedMeshVerts) vtx.y += 0.2f;
        refreshAll();
    });
    QObject::connect(lowerBtn, &QPushButton::clicked, win, [this] {
        PushUndo(st);
        for (auto& vtx : st.loadedMeshVerts) vtx.y -= 0.2f;
        refreshAll();
    });
    QObject::connect(selAllBtn, &QPushButton::clicked, win, [this] { doMeshOp("select_all"); });
    QObject::connect(selNoneBtn, &QPushButton::clicked, win, [this] { doMeshOp("select_none"); });
    return w;
}

void EditorApp::refreshMesh() {
    if (!meshInfoLabel) return;
    bool prev = m_updating;
    m_updating = true;
    meshInfoLabel->setText(QString("Loaded: %1\nVertices: %2 | Tris: %3")
        .arg(st.loadedMeshName.empty() ? "(none)" : QString::fromStdString(st.loadedMeshName))
        .arg(st.loadedMeshVerts.size()).arg(st.loadedMeshTris.size()));
    if (editMeshCombo) {
        QSignalBlocker b(editMeshCombo);
        editMeshCombo->clear();
        editMeshCombo->addItem("(map geometry)", -1);
        for (int i = 0; i < (int)st.modMeshes.size(); ++i)
            editMeshCombo->addItem(QString::fromStdString(st.modMeshes[i].name), i);
        int cur = editMeshCombo->findData(st.openModMesh);
        editMeshCombo->setCurrentIndex(cur >= 0 ? cur : 0);
    }
    if (newMeshNameEdit) {
        QSignalBlocker b(newMeshNameEdit);
        if (newMeshNameEdit->text().toUtf8().constData() != std::string(st.newMeshNameBuf)) newMeshNameEdit->setText(QString::fromUtf8(st.newMeshNameBuf));
    }
    bool hasVert = (st.selectedVertIdx >= 0 && st.selectedVertIdx < (int)st.loadedMeshVerts.size());
    for (int i = 0; i < 3; ++i) {
        if (!vertSpins[i]) continue;
        QSignalBlocker b(vertSpins[i]);
        vertSpins[i]->setEnabled(hasVert);
        if (hasVert) {
            const auto& sv = st.loadedMeshVerts[st.selectedVertIdx];
            vertSpins[i]->setValue(i == 0 ? sv.x : (i == 1 ? sv.y : sv.z));
        }
    }
    if (selectedFaceLabel) {
        selectedFaceLabel->setText(QString("%1 face(s) selected (shift-click adds)").arg(SelectedFaceIndices(st).size()));
    }
    m_updating = prev;
}

// ---------------------------------------------------------------------------
// Textures
// ---------------------------------------------------------------------------
QWidget* EditorApp::buildTexturesPanel() {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(6, 6, 6, 6);
    v->setSpacing(4);
    texInfoLabel = new QLabel(w);
    texInfoLabel->setStyleSheet("color:#9fb0c8;");
    v->addWidget(texInfoLabel);
    auto* row1 = new QHBoxLayout();
    auto* paintBtn = new QPushButton("Paint Untextured Faces", w);
    auto* brushBtn = new QPushButton("Brush from selected face", w);
    row1->addWidget(paintBtn);
    row1->addWidget(brushBtn);
    v->addLayout(row1);
    auto* row2 = new QHBoxLayout();
    auto* expTgaBtn = new QPushButton("Export TIM (.tga)", w);
    auto* impTgaBtn = new QPushButton("Import TGA -> loose TIM", w);
    row2->addWidget(expTgaBtn);
    row2->addWidget(impTgaBtn);
    v->addLayout(row2);
    auto* row3 = new QHBoxLayout();
    auto* expPngBtn = new QPushButton("Export hi-res PNG", w);
    auto* impPngBtn = new QPushButton("Import TGA -> hi-res PNG", w);
    row3->addWidget(expPngBtn);
    row3->addWidget(impPngBtn);
    v->addLayout(row3);
    texFilterEdit = new QLineEdit(w);
    texFilterEdit->setPlaceholderText("Filter (e.g. THR, BG)...");
    texFilterEdit->setClearButtonEnabled(true);
    v->addWidget(texFilterEdit);
    v->addWidget(new QLabel("TIMs (click = brush):", w));
    timList = new QListWidget(w);
    v->addWidget(timList, 1);
    QObject::connect(paintBtn, &QPushButton::clicked, win, [this] {
        if (st.previewTex == 0) return;
        int painted = 0;
        for (auto& t : st.loadedMeshTris) {
            if (t.texId == 0) { t.texId = st.previewTex; painted++; }
        }
        setStatus("Painted " + std::to_string(painted) + " untextured tris with " + st.previewTexName + ".");
        refreshAll();
    });
    QObject::connect(brushBtn, &QPushButton::clicked, win, [this] {
        if (st.selectedTriIdx < 0 || st.selectedTriIdx >= (int)st.loadedMeshTris.size()) return;
        const auto& tr = st.loadedMeshTris[st.selectedTriIdx];
        if (tr.texId == 0) return;
        st.previewTex = tr.texId;
        st.previewTexName = TexKeyForId(st, tr.texId);
        auto sz = st.texSizeCache.find(tr.texId);
        if (sz != st.texSizeCache.end()) { st.previewTexW = sz->second.first; st.previewTexH = sz->second.second; }
        setStatus("Brush: " + st.previewTexName);
        refreshTextures();
    });
    QObject::connect(expTgaBtn, &QPushButton::clicked, win, [this] {
        const EditorState::DiscAsset* ta = FindTimAsset(st, st.previewTexName);
        TimInfo ti;
        if (ta && ReadFileFromBin(ta->fileIdx, ti.raw) && ParseTim(ti.raw, ti)) {
            std::vector<u32> rgba;
            TimDecodeRGBA(ti, 0, rgba);
            std::string tname = TimBaseName(ta->name);
            std::error_code ec;
            fs::path dir = fs::path("mods") / st.currentMod / "textures";
            fs::create_directories(dir, ec);
            fs::path out = dir / (tname + ".tga");
            if (WriteTgaRGBA(out.string(), ti.w, ti.h, rgba))
                setStatus("Exported " + out.string() + " (" + std::to_string(ti.w) + "x" + std::to_string(ti.h) + ")");
        } else {
            setStatus("Pick a .TIM from the list first");
        }
    });
    QObject::connect(impTgaBtn, &QPushButton::clicked, win, [this] {
        const EditorState::DiscAsset* ta = FindTimAsset(st, st.previewTexName);
        TimInfo ti;
        if (ta && ReadFileFromBin(ta->fileIdx, ti.raw) && ParseTim(ti.raw, ti)) {
            std::string tname = TimBaseName(ta->name);
            fs::path in = fs::path("mods") / st.currentMod / "textures" / (tname + ".tga");
            int iw = 0, ih = 0;
            std::vector<u32> img;
            if (ReadTgaRGBA(in.string(), iw, ih, img) && TimImportRGBA(ti, 0, img, iw, ih)) {
                std::error_code ec;
                fs::path outDir = fs::path("gamedata/load/BG");
                fs::create_directories(outDir, ec);
                fs::path out = outDir / (tname + ".TIM");
                FILE* f = std::fopen(out.string().c_str(), "wb");
                if (f) {
                    std::fwrite(ti.raw.data(), 1, ti.raw.size(), f);
                    std::fclose(f);
                    setStatus("Wrote loose TIM " + out.string());
                }
            } else {
                setStatus("Put edited TGA at " + in.string());
            }
        } else {
            setStatus("Pick a .TIM from the list first");
        }
    });
    QObject::connect(expPngBtn, &QPushButton::clicked, win, [this] {
        const EditorState::DiscAsset* ta = FindTimAsset(st, st.previewTexName);
        TimInfo ti;
        if (ta && ReadFileFromBin(ta->fileIdx, ti.raw) && ParseTim(ti.raw, ti)) {
            std::vector<u32> rgba;
            TimDecodeRGBA(ti, 0, rgba);
            std::string tname = TimBaseName(ta->name);
            std::string out = HiresPiecePath(tname, ti.w, ti.h);
            std::error_code ec;
            fs::create_directories(fs::path(out).parent_path(), ec);
            if (WritePngRGBA(out, ti.w, ti.h, rgba))
                setStatus("Wrote hi-res override " + out);
        } else {
            setStatus("Pick a .TIM from the list first");
        }
    });
    QObject::connect(impPngBtn, &QPushButton::clicked, win, [this] {
        const EditorState::DiscAsset* ta = FindTimAsset(st, st.previewTexName);
        TimInfo ti;
        if (ta && ReadFileFromBin(ta->fileIdx, ti.raw) && ParseTim(ti.raw, ti)) {
            std::string tname = TimBaseName(ta->name);
            fs::path in = fs::path("mods") / st.currentMod / "textures" / (tname + ".tga");
            int iw = 0, ih = 0;
            std::vector<u32> img;
            if (ReadTgaRGBA(in.string(), iw, ih, img)) {
                char pieceName[96];
                std::snprintf(pieceName, sizeof(pieceName), "0_0_%d_%d.png", ti.w - 1, ti.h - 1);
                fs::path outDir = fs::path("gamedata") / "load" / "BG" / tname;
                std::error_code ec;
                fs::create_directories(outDir, ec);
                fs::path out = outDir / pieceName;
                if (WritePngRGBA(out.string(), iw, ih, img))
                    setStatus("Wrote hi-res override " + out.string() + " (" + std::to_string(iw) + "x" + std::to_string(ih) + ")");
            } else {
                setStatus("Put edited TGA at " + in.string());
            }
        } else {
            setStatus("Pick a .TIM from the list first");
        }
    });
    QObject::connect(texFilterEdit, &QLineEdit::textChanged, win, [this](const QString& t) {
        if (m_updating) return;
        std::snprintf(st.texFilter, sizeof(st.texFilter), "%s", t.toUtf8().constData());
        refreshTextures();
    });
    QObject::connect(timList, &QListWidget::itemClicked, win, [this](QListWidgetItem* it) {
        if (!it) return;
        int ai = it->data(Qt::UserRole).toInt();
        if (ai < 0 || ai >= (int)st.discAssets.size()) return;
        withGL([&] { LoadTIMTextureFromDisc(st, st.discAssets[ai]); });
        refreshTextures();
        updateStatus();
    });
    return w;
}

void EditorApp::refreshTextures() {
    if (!texInfoLabel) return;
    bool prev = m_updating;
    m_updating = true;
    if (st.previewTex != 0)
        texInfoLabel->setText(QString("Brush: %1 (%2x%3)").arg(QString::fromStdString(st.previewTexName)).arg(st.previewTexW).arg(st.previewTexH));
    else
        texInfoLabel->setText("Click any .TIM below (or in Models) to preview");
    if (timList) {
        QSignalBlocker b(timList);
        timList->clear();
        for (int i = 0; i < (int)st.discAssets.size(); ++i) {
            const auto& a = st.discAssets[i];
            if (a.name.size() < 4 || a.name.substr(a.name.size() - 4) != ".TIM") continue;
            if (st.texFilter[0] && a.name.find(st.texFilter) == std::string::npos) continue;
            auto* it = new QListWidgetItem(QString::fromStdString(a.name));
            it->setData(Qt::UserRole, i);
            timList->addItem(it);
            if (st.previewTexName == a.name) timList->setCurrentItem(it);
        }
    }
    m_updating = prev;
}

// ---------------------------------------------------------------------------
// Collision
// ---------------------------------------------------------------------------
QWidget* EditorApp::buildCollisionPanel() {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(6, 6, 6, 6);
    v->setSpacing(4);
    auto* showChk = new QCheckBox("Show Collision Overlay", w);
    showChk->setChecked(st.showCollision);
    v->addWidget(showChk);
    collisionInfoLabel = new QLabel(w);
    collisionInfoLabel->setStyleSheet("color:#9fb0c8;");
    v->addWidget(collisionInfoLabel);
    auto* leg1 = new QLabel("Orange = walls (0.5m band)");
    leg1->setStyleSheet("color:#8a93a3;");
    auto* leg2 = new QLabel("Green  = floor height markers");
    leg2->setStyleSheet("color:#8a93a3;");
    v->addWidget(leg1);
    v->addWidget(leg2);
    auto* row1 = new QHBoxLayout();
    auto* addFloorBtn = new QPushButton("+ Floor", w);
    auto* addWallBtn = new QPushButton("+ Wall", w);
    auto* autoColBtn = new QPushButton("Auto-Col from Mesh", w);
    row1->addWidget(addFloorBtn);
    row1->addWidget(addWallBtn);
    row1->addWidget(autoColBtn);
    v->addLayout(row1);
    auto* row2 = new QHBoxLayout();
    auto* floorToolBtn = new QPushButton("Floor tool (2 clicks)", w);
    floorToolBtn->setCheckable(true);
    auto* wallToolBtn = new QPushButton("Wall tool (2 clicks)", w);
    wallToolBtn->setCheckable(true);
    row2->addWidget(floorToolBtn);
    row2->addWidget(wallToolBtn);
    v->addLayout(row2);
    auto* row3 = new QHBoxLayout();
    auto* fromSelBtn = new QPushButton("From selected faces", w);
    auto* fromAllBtn = new QPushButton("From all faces", w);
    row3->addWidget(fromSelBtn);
    row3->addWidget(fromAllBtn);
    v->addLayout(row3);
    auto* probeChk = new QCheckBox("Ground probe (hover the mesh)", w);
    probeChk->setChecked(st.groundProbe);
    v->addWidget(probeChk);
    QObject::connect(showChk, &QCheckBox::toggled, win, [this](bool val) { st.showCollision = val; refreshLayers(); if (viewport) viewport->update(); });
    QObject::connect(addFloorBtn, &QPushButton::clicked, win, [this] {
        st.objects.push_back({"floor_" + std::to_string(st.objects.size() + 1), "floor", {st.camPos[0], 0.0f, st.camPos[2]}, {0, 0, 0}, {4.0f, 0.2f, 4.0f}});
        st.selectedIdx = (int)st.objects.size() - 1;
        st.unsaved = true;
        refreshAll();
    });
    QObject::connect(addWallBtn, &QPushButton::clicked, win, [this] {
        st.objects.push_back({"wall_" + std::to_string(st.objects.size() + 1), "wall", {st.camPos[0], 0.0f, st.camPos[2]}, {0, 0, 0}, {4.0f, 2.0f, 0.2f}});
        st.selectedIdx = (int)st.objects.size() - 1;
        st.unsaved = true;
        refreshAll();
    });
    QObject::connect(autoColBtn, &QPushButton::clicked, win, [this] {
        int added = 0;
        for (size_t ti = 0; ti + 1 < st.loadedMeshTris.size() && added < 256; ti += 16) {
            const auto& t = st.loadedMeshTris[ti];
            const auto& a = st.loadedMeshVerts[t.i0];
            const auto& b = st.loadedMeshVerts[t.i1];
            const auto& c = st.loadedMeshVerts[t.i2];
            float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
            float vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
            float ny = uz * vx - ux * vz;
            float nl = std::sqrt((uy * vz - uz * vy) * (uy * vz - uz * vy) + ny * ny + (ux * vy - uy * vx) * (ux * vy - uy * vx));
            if (nl > 1e-4f) {
                if (std::fabs(ny / nl) > 0.65f) {
                    st.colFloors.push_back({(a.x + b.x + c.x) / 3.0f, (a.y + b.y + c.y) / 3.0f, (a.z + b.z + c.z) / 3.0f});
                } else {
                    st.colWalls.push_back({a.x, a.y, a.z, b.x, b.y, b.z});
                }
                added++;
            }
        }
        st.showCollision = true;
        setStatus("Auto-generated " + std::to_string(added) + " collision sample(s) from mesh.");
        refreshAll();
    });
    QObject::connect(floorToolBtn, &QPushButton::clicked, win, [this, floorToolBtn] {
        st.tool = (st.tool == ToolKind::ColFloor) ? ToolKind::None : ToolKind::ColFloor;
        st.toolPoints.clear();
        floorToolBtn->setChecked(st.tool == ToolKind::ColFloor);
        if (st.tool == ToolKind::ColFloor) setStatus("Collision floor: click two opposite corners on the ground (Esc cancels)");
        updateStatus();
    });
    QObject::connect(wallToolBtn, &QPushButton::clicked, win, [this, wallToolBtn] {
        st.tool = (st.tool == ToolKind::ColWall) ? ToolKind::None : ToolKind::ColWall;
        st.toolPoints.clear();
        wallToolBtn->setChecked(st.tool == ToolKind::ColWall);
        if (st.tool == ToolKind::ColWall) setStatus("Collision wall: click two opposite corners on the ground (Esc cancels)");
        updateStatus();
    });
    QObject::connect(fromSelBtn, &QPushButton::clicked, win, [this] {
        int created = CollisionFromFaces(st, false);
        setStatus("Created " + std::to_string(created) + " collision object(s) from the selected face(s)");
        refreshAll();
    });
    QObject::connect(fromAllBtn, &QPushButton::clicked, win, [this] {
        int created = CollisionFromFaces(st, true);
        setStatus("Created " + std::to_string(created) + " collision object(s) from the mesh");
        refreshAll();
    });
    QObject::connect(probeChk, &QCheckBox::toggled, win, [this](bool val) { st.groundProbe = val; if (viewport) viewport->update(); });
    return w;
}

// ---------------------------------------------------------------------------
// Weather & fog
// ---------------------------------------------------------------------------
QWidget* EditorApp::buildWeatherPanel() {
    auto* w = new QWidget;
    auto* form = new QFormLayout(w);
    form->setContentsMargins(6, 6, 6, 6);
    form->setSpacing(6);
    weatherFogChk = new QCheckBox("Enable Fog (live)");
    weatherFogChk->setChecked(st.weatherFog);
    form->addRow(weatherFogChk);
    auto* colRow = new QWidget;
    auto* colLay = new QHBoxLayout(colRow);
    colLay->setContentsMargins(0, 0, 0, 0);
    for (int i = 0; i < 3; ++i) {
        fogColorSpins[i] = makeSpin(colRow, st.fogColor[i], 0.01, 0.0, 1.0);
        fogColorSpins[i]->setDecimals(2);
        colLay->addWidget(fogColorSpins[i]);
        QObject::connect(fogColorSpins[i], QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [this, i](double v) {
            if (m_updating) return;
            st.fogColor[i] = (float)v;
            if (viewport) viewport->update();
        });
    }
    form->addRow("Fog Color", colRow);
    fogStartSpin = makeSpin(w, st.fogStart, 1.0, 0.0, 80.0);
    form->addRow("Fog Start", fogStartSpin);
    fogEndSpin = makeSpin(w, st.fogEnd, 1.0, 5.0, 180.0);
    form->addRow("Fog End", fogEndSpin);
    ambientSpin = makeSpin(w, st.ambientLight, 0.05, 0.1, 2.0);
    form->addRow("Ambient", ambientSpin);
    weatherModeCombo = new QComboBox(w);
    weatherModeCombo->addItems({ "Clear", "Rain", "Snow", "Otherworld" });
    weatherModeCombo->setCurrentIndex(st.weatherMode);
    form->addRow("Preset", weatherModeCombo);
    auto* row = new QHBoxLayout();
    auto* fogDayBtn = new QPushButton("SH1 Fog Day", w);
    auto* darkBtn = new QPushButton("Otherworld Dark", w);
    row->addWidget(fogDayBtn);
    row->addWidget(darkBtn);
    form->addRow(row);
    QObject::connect(weatherFogChk, &QCheckBox::toggled, win, [this](bool v) { st.weatherFog = v; refreshLayers(); if (viewport) viewport->update(); });
    QObject::connect(fogStartSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [this](double v) { if (!m_updating) { st.fogStart = (float)v; if (viewport) viewport->update(); } });
    QObject::connect(fogEndSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [this](double v) { if (!m_updating) { st.fogEnd = (float)v; if (viewport) viewport->update(); } });
    QObject::connect(ambientSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [this](double v) { if (!m_updating) { st.ambientLight = (float)v; if (viewport) viewport->update(); } });
    QObject::connect(weatherModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), win, [this](int i) { if (!m_updating && i >= 0) { st.weatherMode = i; if (viewport) viewport->update(); } });
    QObject::connect(fogDayBtn, &QPushButton::clicked, win, [this] {
        st.weatherFog = true; st.fogColor[0] = 0.45f; st.fogColor[1] = 0.46f; st.fogColor[2] = 0.48f; st.fogStart = 6.0f; st.fogEnd = 40.0f;
        refreshAll();
    });
    QObject::connect(darkBtn, &QPushButton::clicked, win, [this] {
        st.weatherFog = true; st.fogColor[0] = 0.06f; st.fogColor[1] = 0.04f; st.fogColor[2] = 0.05f; st.fogStart = 3.0f; st.fogEnd = 22.0f;
        refreshAll();
    });
    return w;
}

// ---------------------------------------------------------------------------
// UV editor
// ---------------------------------------------------------------------------
QWidget* EditorApp::buildUvPanel() {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(6, 6, 6, 6);
    v->setSpacing(4);
    uvFaceLabel = new QLabel(w);
    uvFaceLabel->setStyleSheet("color:#9fb0c8;");
    v->addWidget(uvFaceLabel);
    uvPreview = new UvPreview(w);
    uvPreview->st = &st;
    uvPreview->onChanged = [this] {
        if (!m_updating) refreshUv();
    };
    v->addWidget(uvPreview, 1);
    static const char* uvLabels[6] = { "UV0", "UV1", "UV2", "V0", "V1", "V2" };
    (void)uvLabels;
    auto* form = new QFormLayout();
    form->setSpacing(3);
    const char* labels[3] = { "UV0 (u,v)", "UV1 (u,v)", "UV2 (u,v)" };
    for (int k = 0; k < 3; ++k) {
        auto* row = new QWidget;
        auto* h = new QHBoxLayout(row);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(4);
        uvSpins[k * 2] = makeSpin(row, 0.0, 0.01, 0.0, 1.0);
        uvSpins[k * 2 + 1] = makeSpin(row, 0.0, 0.01, 0.0, 1.0);
        uvSpins[k * 2]->setDecimals(3);
        uvSpins[k * 2 + 1]->setDecimals(3);
        h->addWidget(uvSpins[k * 2]);
        h->addWidget(uvSpins[k * 2 + 1]);
        form->addRow(labels[k], row);
        for (int c = 0; c < 2; ++c) {
            QDoubleSpinBox* sp = uvSpins[k * 2 + c];
            QObject::connect(sp, QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [this, k, c](double val) {
                if (m_updating) return;
                if (st.selectedTriIdx < 0 || st.selectedTriIdx >= (int)st.loadedMeshTris.size()) return;
                if (!inspectorUndoPushed) { PushUndo(st); inspectorUndoPushed = true; }
                auto& tri = st.loadedMeshTris[st.selectedTriIdx];
                float fv = (float)val;
                if (k == 0) { if (c == 0) tri.u0 = fv; else tri.v0 = fv; }
                else if (k == 1) { if (c == 0) tri.u1 = fv; else tri.v1 = fv; }
                else { if (c == 0) tri.u2 = fv; else tri.v2 = fv; }
                st.unsaved = true;
                if (uvPreview) uvPreview->update();
                if (viewport) viewport->update();
            });
        }
    }
    v->addLayout(form);
    auto* row = new QHBoxLayout();
    auto addOp = [&](const char* text, const char* op) {
        auto* b = new QPushButton(text, w);
        row->addWidget(b);
        QObject::connect(b, &QPushButton::clicked, win, [this, op] { inspectorUndoPushed = false; doMeshOp(op); });
    };
    addOp("Fit", "uv_fit");
    addOp("Turn 90", "uv_turn");
    addOp("Mirror U", "uv_mirror_u");
    addOp("Mirror V", "uv_mirror_v");
    addOp("Half", "uv_half");
    addOp("Double", "uv_double");
    v->addLayout(row);
    return w;
}

void EditorApp::refreshUv() {
    if (!uvFaceLabel) return;
    bool prev = m_updating;
    m_updating = true;
    bool has = (st.selectedTriIdx >= 0 && st.selectedTriIdx < (int)st.loadedMeshTris.size());
    if (has) {
        const auto& tri = st.loadedMeshTris[st.selectedTriIdx];
        uvFaceLabel->setText(QString("Face #%1  (Tex ID: %2)").arg(st.selectedTriIdx).arg((unsigned)tri.texId));
        float uv[6] = { tri.u0, tri.v0, tri.u1, tri.v1, tri.u2, tri.v2 };
        for (int i = 0; i < 6; ++i) {
            if (!uvSpins[i]) continue;
            QSignalBlocker b(uvSpins[i]);
            uvSpins[i]->setEnabled(true);
            uvSpins[i]->setValue(uv[i]);
        }
    } else {
        uvFaceLabel->setText("Select a face in Mesh (Fac mode) to edit its UVs here.");
        for (int i = 0; i < 6; ++i) {
            if (!uvSpins[i]) continue;
            QSignalBlocker b(uvSpins[i]);
            uvSpins[i]->setEnabled(false);
            uvSpins[i]->setValue(0.0);
        }
    }
    if (uvPreview) uvPreview->update();
    m_updating = prev;
}

// ---------------------------------------------------------------------------
// Cameras
// ---------------------------------------------------------------------------
QWidget* EditorApp::buildCamerasPanel() {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(6, 6, 6, 6);
    v->setSpacing(4);
    auto* form = new QFormLayout();
    form->setSpacing(4);
    form->addRow("FreeCam Pos", makeVec3Row(w, camPosSpins[0], camPosSpins[1], camPosSpins[2], st.camPos, 0.25));
    for (int i = 0; i < 3; ++i) {
        QObject::connect(camPosSpins[i], QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [this, i](double val) {
            if (m_updating) return;
            st.camPos[i] = (float)val;
            if (viewport) viewport->update();
        });
    }
    camSpeedSpin = makeSpin(w, st.camSpeed, 1.0, 1.0, 30.0);
    camSpeedSpin->setDecimals(1);
    form->addRow("Fly Speed", camSpeedSpin);
    QObject::connect(camSpeedSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [this](double val) { if (!m_updating) st.camSpeed = (float)val; });
    camFovSpin = makeSpin(w, st.camFov, 1.0, 25.0, 100.0);
    camFovSpin->setDecimals(1);
    form->addRow("Lens FOV", camFovSpin);
    QObject::connect(camFovSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [this](double val) { if (!m_updating) { st.camFov = (float)val; if (viewport) viewport->update(); } });
    v->addLayout(form);
    auto* rowChk = new QHBoxLayout();
    camShowZonesChk = new QCheckBox("Show Camera Zones", w);
    camPiPChk = new QCheckBox("Live PiP", w);
    rowChk->addWidget(camShowZonesChk);
    rowChk->addWidget(camPiPChk);
    v->addLayout(rowChk);
    QObject::connect(camShowZonesChk, &QCheckBox::toggled, win, [this](bool val) { if (m_updating) return; st.showCameras = val; refreshLayers(); if (viewport) viewport->update(); });
    QObject::connect(camPiPChk, &QCheckBox::toggled, win, [this](bool val) { if (m_updating) return; st.showCamPiP = val; if (viewport) viewport->update(); });
    zonesLabel = new QLabel(w);
    zonesLabel->setStyleSheet("color:#9fb0c8;");
    v->addWidget(zonesLabel);
    camZoneList = new QListWidget(w);
    camZoneList->setMaximumHeight(150);
    v->addWidget(camZoneList);
    QObject::connect(camZoneList, &QListWidget::currentRowChanged, win, [this](int row) {
        if (m_updating) return;
        st.selectedCamZone = row;
        refreshCameras();
        if (viewport) viewport->update();
    });
    auto* zForm = new QFormLayout();
    zForm->setSpacing(3);
    const char* zLabels[8] = { "SW Min X", "SW Max X", "SW Min Z", "SW Max Z", "RD Min X", "RD Max X", "RD Min Z", "RD Max Z" };
    for (int i = 0; i < 8; ++i) {
        zoneSpins[i] = makeSpin(w, 0.0, 0.25);
        zForm->addRow(zLabels[i], zoneSpins[i]);
        QObject::connect(zoneSpins[i], QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [this, i](double val) {
            if (m_updating) return;
            if (st.selectedCamZone < 0 || st.selectedCamZone >= (int)st.camZones.size()) return;
            auto& z = st.camZones[st.selectedCamZone];
            float fv = (float)val;
            switch (i) {
                case 0: z.swMinX = fv; break;
                case 1: z.swMaxX = fv; break;
                case 2: z.swMinZ = fv; break;
                case 3: z.swMaxZ = fv; break;
                case 4: z.rdMinX = fv; break;
                case 5: z.rdMaxX = fv; break;
                case 6: z.rdMinZ = fv; break;
                default: z.rdMaxZ = fv; break;
            }
            if (viewport) viewport->update();
        });
    }
    v->addLayout(zForm);
    auto* flyZoneBtn = new QPushButton("Fly to Zone", w);
    v->addWidget(flyZoneBtn);
    QObject::connect(flyZoneBtn, &QPushButton::clicked, win, [this] {
        if (st.selectedCamZone < 0 || st.selectedCamZone >= (int)st.camZones.size()) return;
        const auto& z = st.camZones[st.selectedCamZone];
        st.camPos[0] = (z.swMinX + z.swMaxX) * 0.5f;
        st.camPos[1] = 18.0f;
        st.camPos[2] = (z.swMinZ + z.swMaxZ) * 0.5f + 18.0f;
        st.camPitch = -0.65f;
        st.camYaw = 0.0f;
        refreshAll();
    });
    auto* newCamBtn = new QPushButton("New camera zone", w);
    v->addWidget(newCamBtn);
    QObject::connect(newCamBtn, &QPushButton::clicked, win, [this] {
        PushUndo(st);
        EditorObject co;
        co.id = "cam_" + std::to_string(st.objects.size() + 1);
        co.kind = "camera";
        co.pos[0] = st.camPos[0]; co.pos[1] = 0.0f; co.pos[2] = st.camPos[2];
        co.scale[0] = 6.0f; co.scale[1] = 2.0f; co.scale[2] = 6.0f;
        st.objects.push_back(co);
        st.selectedIdx = (int)st.objects.size() - 1;
        st.unsaved = true;
        refreshAll();
    });
    modCamsLabel = new QLabel("Mod camera zones (objects):", w);
    modCamsLabel->setStyleSheet("color:#9fb0c8;");
    v->addWidget(modCamsLabel);
    camObjList = new QListWidget(w);
    camObjList->setMaximumHeight(110);
    v->addWidget(camObjList);
    QObject::connect(camObjList, &QListWidget::itemClicked, win, [this](QListWidgetItem* it) {
        if (!it) return;
        int idx = it->data(Qt::UserRole).toInt();
        if (idx < 0 || idx >= (int)st.objects.size()) return;
        st.multiSelected.clear();
        st.selectedIdx = idx;
        st.selectedCamZone = -1;
        st.selectedWorldIdx = st.selectedEventIdx = st.selectedSpawnIdx = st.selectedPointIdx = -1;
        refreshAll();
    });
    auto* flyCamBtn = new QPushButton("Fly to camera", w);
    v->addWidget(flyCamBtn);
    QObject::connect(flyCamBtn, &QPushButton::clicked, win, [this] {
        if (st.selectedIdx < 0 || st.selectedIdx >= (int)st.objects.size()) return;
        const auto& co = st.objects[st.selectedIdx];
        if (co.kind != "camera") return;
        st.camPos[0] = co.pos[0]; st.camPos[1] = co.pos[1] + 1.6f; st.camPos[2] = co.pos[2];
        st.camYaw = co.rot[1] * 3.14159265f / 180.0f;
        st.camPitch = 0.0f;
        if (viewport) viewport->update();
    });
    v->addStretch(1);
    return w;
}

void EditorApp::refreshCameras() {
    if (!zonesLabel) return;
    bool prev = m_updating;
    m_updating = true;
    if (camPosSpins[0]) {
        for (int i = 0; i < 3; ++i) {
            QSignalBlocker b(camPosSpins[i]);
            camPosSpins[i]->setValue(st.camPos[i]);
        }
    }
    if (camSpeedSpin) { QSignalBlocker b(camSpeedSpin); camSpeedSpin->setValue(st.camSpeed); }
    if (camFovSpin) { QSignalBlocker b(camFovSpin); camFovSpin->setValue(st.camFov); }
    if (camShowZonesChk) { QSignalBlocker b(camShowZonesChk); camShowZonesChk->setChecked(st.showCameras); }
    if (camPiPChk) { QSignalBlocker b(camPiPChk); camPiPChk->setChecked(st.showCamPiP); }
    zonesLabel->setText(QString("Zones (vc_road_data.h): %1").arg(st.camZones.size()));
    if (camZoneList) {
        QSignalBlocker b(camZoneList);
        camZoneList->clear();
        for (int i = 0; i < (int)st.camZones.size(); ++i) {
            camZoneList->addItem(QString("Zone %1 (%2)").arg(i).arg(QString::fromStdString(st.camZones[i].camType)));
        }
        if (st.selectedCamZone >= 0 && st.selectedCamZone < camZoneList->count()) camZoneList->setCurrentRow(st.selectedCamZone);
    }
    bool hasZone = (st.selectedCamZone >= 0 && st.selectedCamZone < (int)st.camZones.size());
    if (hasZone) {
        const auto& z = st.camZones[st.selectedCamZone];
        float vals[8] = { z.swMinX, z.swMaxX, z.swMinZ, z.swMaxZ, z.rdMinX, z.rdMaxX, z.rdMinZ, z.rdMaxZ };
        for (int i = 0; i < 8; ++i) {
            if (!zoneSpins[i]) continue;
            QSignalBlocker b(zoneSpins[i]);
            zoneSpins[i]->setEnabled(true);
            zoneSpins[i]->setValue(vals[i]);
        }
    } else {
        for (int i = 0; i < 8; ++i) {
            if (!zoneSpins[i]) continue;
            QSignalBlocker b(zoneSpins[i]);
            zoneSpins[i]->setEnabled(false);
        }
    }
    if (camObjList) {
        QSignalBlocker b(camObjList);
        camObjList->clear();
        for (int i = 0; i < (int)st.objects.size(); ++i) {
            if (st.objects[i].kind != "camera") continue;
            auto* it = new QListWidgetItem(QString::fromStdString(st.objects[i].id));
            it->setData(Qt::UserRole, i);
            camObjList->addItem(it);
            if (st.selectedIdx == i) camObjList->setCurrentItem(it);
        }
    }
    m_updating = prev;
}

// ---------------------------------------------------------------------------
// Layers
// ---------------------------------------------------------------------------
QWidget* EditorApp::buildLayersPanel() {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(6, 6, 6, 6);
    v->setSpacing(2);
    auto addLayer = [&](const char* label, bool EditorState::* field) {
        auto* c = new QCheckBox(label, w);
        c->setChecked(st.*field);
        QObject::connect(c, &QCheckBox::toggled, win, [this, field](bool val) {
            if (m_updating) return;
            st.*field = val;
            for (auto& va : viewActions) { QSignalBlocker b(va.first); va.first->setChecked(st.*(va.second)); }
            if (viewport) viewport->update();
        });
        v->addWidget(c);
        layerToggles.push_back({c, field});
    };
    addLayer("Grid", &EditorState::showGrid);
    addLayer("Ground / Asphalt", &EditorState::showGround);
    addLayer("Wireframe", &EditorState::showWireframe);
    addLayer("Models", &EditorState::showModels);
    addLayer("Collision", &EditorState::showCollision);
    addLayer("Cameras", &EditorState::showCameras);
    addLayer("Billboards / Foliage", &EditorState::showBillboards);
    addLayer("Rooms", &EditorState::showRooms);
    addLayer("World objects", &EditorState::showWorldObjects);
    addLayer("Spawns", &EditorState::showSpawns);
    addLayer("Doors", &EditorState::showDoors);
    addLayer("Events", &EditorState::showEvents);
    addLayer("Map points", &EditorState::showMapPoints);
    weatherFogLayerChk = new QCheckBox("Fog preview", w);
    weatherFogLayerChk->setChecked(st.weatherFog);
    QObject::connect(weatherFogLayerChk, &QCheckBox::toggled, win, [this](bool val) {
        if (m_updating) return;
        st.weatherFog = val;
        if (weatherFogChk) { QSignalBlocker b(weatherFogChk); weatherFogChk->setChecked(val); }
        if (viewport) viewport->update();
    });
    v->addWidget(weatherFogLayerChk);
    v->addStretch(1);
    return w;
}

void EditorApp::refreshLayers() {
    bool prev = m_updating;
    m_updating = true;
    for (auto& lt : layerToggles) {
        QSignalBlocker b(lt.first);
        lt.first->setChecked(st.*(lt.second));
    }
    if (weatherFogLayerChk) { QSignalBlocker b(weatherFogLayerChk); weatherFogLayerChk->setChecked(st.weatherFog); }
    if (weatherFogChk) { QSignalBlocker b(weatherFogChk); weatherFogChk->setChecked(st.weatherFog); }
    if (camShowZonesChk) { QSignalBlocker b(camShowZonesChk); camShowZonesChk->setChecked(st.showCameras); }
    if (collisionInfoLabel) {
        collisionInfoLabel->setText(QString("Walls (subcells): %1\nFloors (surfaces): %2").arg(st.colWalls.size()).arg(st.colFloors.size()));
    }
    if (fogColorSpins[0]) {
        for (int i = 0; i < 3; ++i) {
            QSignalBlocker b(fogColorSpins[i]);
            fogColorSpins[i]->setValue(st.fogColor[i]);
        }
    }
    if (fogStartSpin) { QSignalBlocker b(fogStartSpin); fogStartSpin->setValue(st.fogStart); }
    if (fogEndSpin) { QSignalBlocker b(fogEndSpin); fogEndSpin->setValue(st.fogEnd); }
    if (ambientSpin) { QSignalBlocker b(ambientSpin); ambientSpin->setValue(st.ambientLight); }
    if (weatherModeCombo) { QSignalBlocker b(weatherModeCombo); weatherModeCombo->setCurrentIndex(st.weatherMode); }
    m_updating = prev;
}

// ---------------------------------------------------------------------------
// Lua editor
// ---------------------------------------------------------------------------
QWidget* EditorApp::buildLuaPanel() {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(6, 6, 6, 6);
    v->setSpacing(4);
    auto* row = new QHBoxLayout();
    auto* reloadBtn = new QPushButton("Reload Script", w);
    auto* saveBtn = new QPushButton("Save Script", w);
    luaStatusLabel = new QLabel(w);
    luaStatusLabel->setStyleSheet("color:#8a93a3;");
    row->addWidget(reloadBtn);
    row->addWidget(saveBtn);
    row->addWidget(luaStatusLabel, 1);
    v->addLayout(row);
    auto* snipRow = new QHBoxLayout();
    struct Snip { const char* label; const char* text; };
    static const Snip kSnips[] = {
        { "+msg", "\nsh.show_message(\"Hello!\")" },
        { "+flag", "\nsh.set_flag(\"key\", true)" },
        { "+tp", "\nsh.set_player_pos(0, 0, 0)" },
        { "+map", "\nsh.load_map(\"map0_s01\")" },
        { "+trig", "\nfunction sh.on_trigger(id, kind)\n  sh.log(id .. \" \" .. kind)\nend" },
    };
    for (const auto& sn : kSnips) {
        auto* b = new QPushButton(sn.label, w);
        snipRow->addWidget(b);
        QObject::connect(b, &QPushButton::clicked, win, [this, sn] {
            size_t curLen = std::strlen(st.luaScriptBuf);
            size_t addLen = std::strlen(sn.text);
            if (curLen + addLen + 2 < sizeof(st.luaScriptBuf)) std::strcat(st.luaScriptBuf, sn.text);
            refreshLua();
        });
    }
    v->addLayout(snipRow);
    luaEdit = new QPlainTextEdit(w);
    QFont mono("Consolas");
    mono.setStyleHint(QFont::Monospace);
    mono.setPointSize(10);
    luaEdit->setFont(mono);
    v->addWidget(luaEdit, 1);
    QObject::connect(luaEdit, &QPlainTextEdit::textChanged, win, [this] {
        if (m_updating || !luaEdit) return;
        QByteArray bytes = luaEdit->toPlainText().toUtf8();
        size_t n = std::min((size_t)bytes.size(), sizeof(st.luaScriptBuf) - 1);
        std::memcpy(st.luaScriptBuf, bytes.constData(), n);
        st.luaScriptBuf[n] = '\0';
    });
    QObject::connect(reloadBtn, &QPushButton::clicked, win, [this] { LoadLuaScript(st); refreshLua(); });
    QObject::connect(saveBtn, &QPushButton::clicked, win, [this] { SaveLuaScript(st); refreshLua(); updateStatus(); });
    return w;
}

void EditorApp::refreshLua() {
    if (!luaEdit) return;
    if (!st.luaLoaded) LoadLuaScript(st);
    bool prev = m_updating;
    m_updating = true;
    QString cur = QString::fromUtf8(st.luaScriptBuf);
    if (luaEdit->toPlainText() != cur) luaEdit->setPlainText(cur);
    int lineCnt = 1;
    for (const char* p = st.luaScriptBuf; *p; ++p) if (*p == '\n') lineCnt++;
    if (luaStatusLabel) luaStatusLabel->setText(QString("%1 lines | %2").arg(lineCnt).arg(QString::fromStdString(st.luaStatus)));
    m_updating = prev;
}

// ---------------------------------------------------------------------------
// Mod panel
// ---------------------------------------------------------------------------
QWidget* EditorApp::buildModPanel() {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(6, 6, 6, 6);
    v->setSpacing(4);
    modInfoLabel = new QLabel(w);
    modInfoLabel->setStyleSheet("color:#9fb0c8;");
    modInfoLabel->setWordWrap(true);
    v->addWidget(modInfoLabel);
    auto* row1 = new QHBoxLayout();
    auto* saveBtn = new QPushButton("Save (Ctrl+S)", w);
    auto* playBtn = new QPushButton("Play Mod", w);
    row1->addWidget(saveBtn);
    row1->addWidget(playBtn);
    v->addLayout(row1);
    syncDirEdit = new QLineEdit(QString::fromUtf8(st.syncToDir));
    syncDirEdit->setPlaceholderText("Sync to folder (optional)");
    syncDirEdit->setToolTip("After each save the files are also copied to this folder (maps/<map>/..., meshes/...)");
    v->addWidget(syncDirEdit);
    v->addWidget(new QLabel("Installed Mods (mods/):", w));
    modList = new QListWidget(w);
    modList->setMaximumHeight(130);
    v->addWidget(modList);
    v->addWidget(new QLabel("Create / Open Story Mod", w));
    auto* createRow = new QHBoxLayout();
    newModIdEdit = new QLineEdit(QString::fromUtf8(st.newModIdBuf));
    newModIdEdit->setPlaceholderText("Id");
    newModNameEdit = new QLineEdit(QString::fromUtf8(st.newModNameBuf));
    newModNameEdit->setPlaceholderText("Name");
    auto* createBtn = new QPushButton("Create mod.json", w);
    createRow->addWidget(newModIdEdit);
    createRow->addWidget(newModNameEdit);
    createRow->addWidget(createBtn);
    v->addLayout(createRow);
    auto* renameRow = new QHBoxLayout();
    renameModEdit = new QLineEdit(QString::fromStdString(st.currentMod));
    auto* renameBtn = new QPushButton("Rename mod", w);
    renameRow->addWidget(renameModEdit, 1);
    renameRow->addWidget(renameBtn);
    v->addLayout(renameRow);
    v->addWidget(new QLabel("Add story (mod.json):", w));
    auto* storyRow = new QHBoxLayout();
    storyIdEdit = new QLineEdit("extra");
    storyIdEdit->setPlaceholderText("id");
    storyTitleEdit = new QLineEdit("Extra");
    storyTitleEdit->setPlaceholderText("title");
    storyStartEdit = new QLineEdit();
    storyStartEdit->setPlaceholderText("start_map");
    auto* addStoryBtn = new QPushButton("Add story", w);
    storyRow->addWidget(storyIdEdit);
    storyRow->addWidget(storyTitleEdit);
    storyRow->addWidget(storyStartEdit);
    storyRow->addWidget(addStoryBtn);
    v->addLayout(storyRow);
    v->addWidget(new QLabel("Backups (.editor_backups):", w));
    backupList = new QListWidget(w);
    backupList->setMaximumHeight(100);
    v->addWidget(backupList);
    v->addStretch(1);

    QObject::connect(saveBtn, &QPushButton::clicked, win, [this] { SaveModObjects(st); refreshAll(); });
    QObject::connect(playBtn, &QPushButton::clicked, win, [this] {
        SaveModObjects(st);
        std::string exePath = QCoreApplication::applicationDirPath().toStdString() + "/SilentHillPC.exe";
        char cmd[768];
        std::snprintf(cmd, sizeof(cmd), "start \"\" \"%s\" --mod %s", exePath.c_str(), st.currentMod.c_str());
        std::system(cmd);
        setStatus("Launched SilentHillPC.exe --mod " + st.currentMod);
    });
    QObject::connect(syncDirEdit, &QLineEdit::textChanged, win, [this](const QString& t) {
        if (m_updating) return;
        std::snprintf(st.syncToDir, sizeof(st.syncToDir), "%s", t.toUtf8().constData());
    });
    QObject::connect(modList, &QListWidget::itemClicked, win, [this](QListWidgetItem* it) {
        if (!it) return;
        openMod(it->text().toStdString());
    });
    QObject::connect(newModIdEdit, &QLineEdit::textChanged, win, [this](const QString& t) {
        if (!m_updating) std::snprintf(st.newModIdBuf, sizeof(st.newModIdBuf), "%s", t.toUtf8().constData());
    });
    QObject::connect(newModNameEdit, &QLineEdit::textChanged, win, [this](const QString& t) {
        if (!m_updating) std::snprintf(st.newModNameBuf, sizeof(st.newModNameBuf), "%s", t.toUtf8().constData());
    });
    QObject::connect(createBtn, &QPushButton::clicked, win, [this] {
        std::error_code ec;
        fs::path modDir = fs::path("mods") / st.newModIdBuf;
        fs::create_directories(modDir / "maps" / st.currentMap, ec);
        fs::create_directories(modDir / "scripts", ec);
        fs::create_directories(modDir / "text" / "en", ec);
        FILE* mf = std::fopen((modDir / "mod.json").string().c_str(), "wb");
        if (mf) {
            std::fprintf(mf,
                "{\n  \"format\": 1,\n  \"id\": \"%s\",\n  \"name\": \"%s\",\n  \"version\": \"0.1.0\",\n  \"gameplay\": true,\n  \"scripts\": true,\n  \"stories\": [\n    {\n      \"id\": \"main\",\n      \"title\": \"%s\",\n      \"start_map\": \"%s\"\n    }\n  ]\n}\n",
                st.newModIdBuf, st.newModNameBuf, st.newModNameBuf, st.currentMap.c_str());
            std::fclose(mf);
            st.currentMod = st.newModIdBuf;
            LoadModObjects(st);
            setStatus(std::string("Created mods/") + st.newModIdBuf + "/mod.json");
            refreshAll();
        }
    });
    QObject::connect(renameBtn, &QPushButton::clicked, win, [this] {
        std::string newId = renameModEdit ? renameModEdit->text().toStdString() : std::string();
        std::error_code ec;
        fs::path oldDir = fs::path("mods") / st.currentMod;
        fs::path newDir = fs::path("mods") / newId;
        if (!newId.empty() && newId != st.currentMod &&
            newId.find_first_of("\\/:*?\"<>| ") == std::string::npos &&
            fs::exists(oldDir, ec) && !fs::exists(newDir, ec)) {
            fs::rename(oldDir, newDir, ec);
            if (!ec) {
                fs::path mj = newDir / "mod.json";
                FILE* f = std::fopen(mj.string().c_str(), "rb");
                if (f) {
                    std::string text;
                    char buf[4096];
                    size_t n;
                    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
                    std::fclose(f);
                    std::string oldNeedle = "\"id\": \"" + st.currentMod + "\"";
                    std::string newNeedle = "\"id\": \"" + newId + "\"";
                    size_t pos = text.find(oldNeedle);
                    if (pos != std::string::npos) {
                        text.replace(pos, oldNeedle.size(), newNeedle);
                        f = std::fopen(mj.string().c_str(), "wb");
                        if (f) { std::fwrite(text.data(), 1, text.size(), f); std::fclose(f); }
                    }
                }
                setStatus("Renamed mod to '" + newId + "'");
                st.currentMod = newId;
                LoadModObjects(st);
                ScanModMeshes(st);
                st.openModMesh = -1;
                refreshAll();
            } else {
                setStatus("Rename failed (folder exists or in use)");
            }
        } else {
            setStatus("Invalid mod id or target exists");
        }
    });
    QObject::connect(addStoryBtn, &QPushButton::clicked, win, [this] {
        fs::path mj = fs::path("mods") / st.currentMod / "mod.json";
        std::string text;
        FILE* f = std::fopen(mj.string().c_str(), "rb");
        if (!f) { setStatus("No mod.json for this mod"); return; }
        {
            char buf[4096];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
        }
        std::fclose(f);
        std::string sid = storyIdEdit ? storyIdEdit->text().toStdString() : "extra";
        std::string stitle = storyTitleEdit ? storyTitleEdit->text().toStdString() : "Extra";
        std::string smap = (storyStartEdit && !storyStartEdit->text().isEmpty()) ? storyStartEdit->text().toStdString() : st.currentMap;
        size_t stp = text.find("\"stories\"");
        if (stp == std::string::npos) { setStatus("No stories array in mod.json"); return; }
        size_t lb = text.find('[', stp);
        if (lb == std::string::npos) { setStatus("No stories array in mod.json"); return; }
        int depth = 0;
        size_t rb = lb;
        for (; rb < text.size(); ++rb) {
            if (text[rb] == '[') depth++;
            else if (text[rb] == ']') { depth--; if (depth == 0) break; }
        }
        if (rb >= text.size()) { setStatus("Malformed stories array"); return; }
        std::string entry = std::string("{\"id\": \"") + sid + "\", \"title\": \"" + stitle + "\", \"start_map\": \"" + smap + "\"}";
        bool empty = true;
        for (size_t k = lb + 1; k < rb; ++k) {
            if (text[k] != ' ' && text[k] != '\n' && text[k] != '\r' && text[k] != '\t') { empty = false; break; }
        }
        std::string ins = empty ? ("\n    " + entry + "\n  ") : (",\n    " + entry + "\n  ");
        text.insert(rb, ins);
        FILE* wf = std::fopen(mj.string().c_str(), "wb");
        if (wf) { std::fwrite(text.data(), 1, text.size(), wf); std::fclose(wf); }
        setStatus("Added story '" + sid + "'");
    });
    QObject::connect(backupList, &QListWidget::itemDoubleClicked, win, [this](QListWidgetItem* it) {
        if (!it) return;
        std::string b = it->text().toStdString();
        std::error_code ec;
        fs::path src = fs::path("mods") / st.currentMod / ".editor_backups" / b / "maps" / st.currentMap / "editor_objects.json";
        fs::path dst = fs::path("mods") / st.currentMod / "maps" / st.currentMap / "editor_objects.json";
        if (fs::exists(src, ec)) {
            fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
            LoadModObjects(st);
            setStatus("Restored backup " + b);
            refreshAll();
        }
    });
    return w;
}

void EditorApp::refreshModPanel() {
    if (!modInfoLabel) return;
    bool prev = m_updating;
    m_updating = true;
    modInfoLabel->setText(QString("Mod ID: %1\nMap: %2\nBillboards in view: %3")
        .arg(QString::fromStdString(st.currentMod))
        .arg(QString::fromStdString(st.currentMap))
        .arg(st.billboards.size()));
    if (modList) {
        QSignalBlocker b(modList);
        modList->clear();
        std::error_code ec;
        if (fs::exists("mods", ec)) {
            for (const auto& entry : fs::directory_iterator("mods", ec)) {
                if (!entry.is_directory()) continue;
                std::string mid = entry.path().filename().string();
                if (fs::exists(entry.path() / "mod.json", ec)) {
                    modList->addItem(QString::fromStdString(mid));
                    if (st.currentMod == mid) modList->setCurrentRow(modList->count() - 1);
                }
            }
        }
    }
    if (backupList) {
        QSignalBlocker b(backupList);
        backupList->clear();
        std::error_code ec;
        fs::path bRoot = fs::path("mods") / st.currentMod / ".editor_backups";
        std::vector<std::string> backups;
        if (fs::exists(bRoot, ec)) {
            for (const auto& e : fs::directory_iterator(bRoot, ec))
                if (e.is_directory(ec)) backups.push_back(e.path().filename().string());
        }
        std::sort(backups.begin(), backups.end(), std::greater<std::string>());
        int shown = 0;
        for (const auto& b : backups) {
            if (shown++ >= 8) break;
            backupList->addItem(QString::fromStdString(b));
        }
        if (backups.empty()) backupList->addItem("(none)");
    }
    if (renameModEdit) {
        QSignalBlocker b(renameModEdit);
        if (renameModEdit->text() != QString::fromStdString(st.currentMod)) renameModEdit->setText(QString::fromStdString(st.currentMod));
    }
    if (syncDirEdit) { QSignalBlocker b(syncDirEdit); syncDirEdit->setText(QString::fromUtf8(st.syncToDir)); }
    m_updating = prev;
}

// ---------------------------------------------------------------------------
// Grid & point
// ---------------------------------------------------------------------------
QWidget* EditorApp::buildGridPanel() {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(6, 6, 6, 6);
    v->setSpacing(4);
    auto* row = new QHBoxLayout();
    auto* topBtn = new QPushButton("Top", w);
    auto* frontBtn = new QPushButton("Front", w);
    auto* sideBtn = new QPushButton("Side", w);
    row->addWidget(topBtn); row->addWidget(frontBtn); row->addWidget(sideBtn);
    v->addLayout(row);
    QObject::connect(topBtn, &QPushButton::clicked, win, [this] { st.camPitch = -1.5f; st.camYaw = 0.0f; if (viewport) viewport->update(); });
    QObject::connect(frontBtn, &QPushButton::clicked, win, [this] { st.camPitch = 0.0f; st.camYaw = 0.0f; if (viewport) viewport->update(); });
    QObject::connect(sideBtn, &QPushButton::clicked, win, [this] { st.camPitch = 0.0f; st.camYaw = 1.5708f; if (viewport) viewport->update(); });
    gridInfoLabel = new QLabel(w);
    gridInfoLabel->setStyleSheet("color:#8a93a3;");
    gridInfoLabel->setWordWrap(true);
    v->addWidget(gridInfoLabel);
    auto* mirrorCursor = new QCheckBox("Mirror about 3D cursor", w);
    mirrorCursor->setChecked(st.mirrorAboutCursor);
    QObject::connect(mirrorCursor, &QCheckBox::toggled, win, [this](bool val) { st.mirrorAboutCursor = val; });
    v->addWidget(mirrorCursor);
    auto* row2 = new QHBoxLayout();
    auto* newMeshBtn = new QPushButton("Open Mods Folder", w);
    row2->addWidget(newMeshBtn);
    v->addLayout(row2);
    QObject::connect(newMeshBtn, &QPushButton::clicked, win, [this] {
        std::error_code mkEc;
        fs::create_directories("mods", mkEc);
        QDesktopServices::openUrl(QUrl::fromLocalFile(QDir::current().absoluteFilePath("mods")));
    });
    return w;
}

// ---------------------------------------------------------------------------
// Console
// ---------------------------------------------------------------------------
QWidget* EditorApp::buildConsolePanel() {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(6, 6, 6, 6);
    v->setSpacing(4);
    auto* mcpRow = new QHBoxLayout();
    mcpLabel2 = new QLabel(w);
    auto* startBtn = new QPushButton("Start MCP", w);
    auto* stopBtn = new QPushButton("Stop MCP", w);
    mcpRow->addWidget(mcpLabel2, 1);
    mcpRow->addWidget(startBtn);
    mcpRow->addWidget(stopBtn);
    v->addLayout(mcpRow);
    consoleLog = new QPlainTextEdit(w);
    consoleLog->setReadOnly(true);
    consoleLog->setMaximumBlockCount(500);
    QFont mono("Consolas");
    mono.setStyleHint(QFont::Monospace);
    mono.setPointSize(9);
    consoleLog->setFont(mono);
    v->addWidget(consoleLog, 1);
    consoleInput = new QLineEdit(w);
    consoleInput->setPlaceholderText("Command (try help)");
    v->addWidget(consoleInput);
    QObject::connect(startBtn, &QPushButton::clicked, win, [this] {
#ifdef _WIN32
        McpStart();
        updateStatus();
#endif
    });
    QObject::connect(stopBtn, &QPushButton::clicked, win, [this] {
#ifdef _WIN32
        McpStop();
        updateStatus();
#endif
    });
    QObject::connect(consoleInput, &QLineEdit::returnPressed, win, [this] {
        if (!consoleInput) return;
        std::string cmd = consoleInput->text().toStdString();
        consoleInput->clear();
        ExecuteEditorCommand(st, cmd);
        refreshAll();
    });
    return w;
}

void EditorApp::refreshConsole() {
    syncConsoleLog();
    if (mcpLabel2) {
#ifdef _WIN32
        bool on = g_mcpListen != INVALID_SOCKET;
        mcpLabel2->setText(on ? "MCP: listening on http://127.0.0.1:8765/mcp" : "MCP server stopped");
        mcpLabel2->setStyleSheet(on ? "color:#73f28c;" : "color:#8a93a3;");
#else
        mcpLabel2->setText("MCP server unavailable on this platform");
#endif
    }
}

// ---------------------------------------------------------------------------
// Model viewer
// ---------------------------------------------------------------------------
QWidget* EditorApp::buildModelViewerPanel() {
    auto* w = new QWidget;
    w->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    w->setMinimumHeight(40);
    auto* root = new QHBoxLayout(w);
    root->setContentsMargins(6, 6, 6, 6);
    root->setSpacing(6);
    auto* left = new QWidget(w);
    left->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    auto* lv = new QVBoxLayout(left);
    lv->setContentsMargins(0, 0, 0, 0);
    lv->setSpacing(4);
    mvFilterEdit = new QLineEdit(left);
    mvFilterEdit->setPlaceholderText("Search characters and loaded models...");
    mvFilterEdit->setClearButtonEnabled(true);
    lv->addWidget(mvFilterEdit);
    auto* tabRow = new QHBoxLayout();
    mvTabCombo = new QComboBox(left);
    mvTabCombo->addItems({ "All", "Characters", "Models", "Map Props" });
    mvFolderCombo = new QComboBox(left);
    mvFolderCombo->addItems({ "Every folder", "\\CHARA\\", "\\ANIM\\", "\\ITEM\\", "\\BG\\" });
    tabRow->addWidget(mvTabCombo);
    tabRow->addWidget(mvFolderCombo, 1);
    lv->addLayout(tabRow);
    mvList = new QListWidget(left);
    mvList->setMinimumWidth(240);
    mvList->setMinimumHeight(40);
    mvList->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    lv->addWidget(mvList, 1);
    root->addWidget(left, 0);

    auto* right = new QWidget(w);
    right->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto* rv = new QVBoxLayout(right);
    rv->setContentsMargins(0, 0, 0, 0);
    rv->setSpacing(4);
    mvInfoLabel = new QLabel(right);
    mvInfoLabel->setStyleSheet("color:#9fb0c8;");
    rv->addWidget(mvInfoLabel);
    auto* ctlRow = new QHBoxLayout();
    mvLitChk = new QCheckBox("Lit", right);
    mvWireChk = new QCheckBox("Wireframe", right);
    mvSkelChk = new QCheckBox("Skeleton", right);
    mvSpinChk = new QCheckBox("Keep turning", right);
    auto* resetViewBtn = new QPushButton("Reset view", right);
    mvPlayBtn = new QPushButton("Pause", right);
    auto* placeBtn = new QPushButton("Place at Camera", right);
    ctlRow->addWidget(mvLitChk);
    ctlRow->addWidget(mvWireChk);
    ctlRow->addWidget(mvSkelChk);
    ctlRow->addWidget(mvSpinChk);
    ctlRow->addWidget(resetViewBtn);
    ctlRow->addWidget(mvPlayBtn);
    ctlRow->addWidget(placeBtn);
    rv->addLayout(ctlRow);
    auto* selRow = new QHBoxLayout();
    mvAnmCombo = new QComboBox(right);
    mvAnmCombo->setMinimumWidth(170);
    mvSubCombo = new QComboBox(right);
    mvSubCombo->setMinimumWidth(150);
    mvKfSpin = makeSpin(right, 0.0, 1.0, 0.0, 1000.0);
    mvKfSpin->setDecimals(1);
    mvKfSpin->setPrefix("KF ");
    mvFpsSpin = makeSpin(right, st.mvAnimFps, 1.0, 1.0, 30.0);
    mvFpsSpin->setDecimals(0);
    mvFpsSpin->setPrefix("FPS ");
    selRow->addWidget(mvAnmCombo);
    selRow->addWidget(mvSubCombo);
    selRow->addWidget(mvKfSpin);
    selRow->addWidget(mvFpsSpin);
    selRow->addStretch(1);
    rv->addLayout(selRow);
    modelViewer = new ModelViewerWidget(right);
    modelViewer->st = &st;
    rv->addWidget(modelViewer, 1);
    root->addWidget(right, 1);

    QObject::connect(mvFilterEdit, &QLineEdit::textChanged, win, [this](const QString& t) {
        if (m_updating) return;
        std::snprintf(st.mvFilter, sizeof(st.mvFilter), "%s", t.toUtf8().constData());
        refreshModelViewer();
    });
    QObject::connect(mvTabCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), win, [this](int i) {
        if (m_updating) return;
        st.mvTab = i;
        refreshModelViewer();
    });
    QObject::connect(mvFolderCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), win, [this](int) { refreshModelViewer(); });
    QObject::connect(mvList, &QListWidget::itemClicked, win, [this](QListWidgetItem* it) {
        if (!it) return;
        int kind = it->data(Qt::UserRole).toInt();
        int idx = it->data(Qt::UserRole + 1).toInt();
        if (kind == 0) {
            if (idx < 0 || idx >= (int)(sizeof(kCharaList) / sizeof(kCharaList[0]))) return;
            withGL([&] { LoadPreviewChara(st, kCharaList[idx]); });
        } else if (kind == 2) {
            int subIdx = it->data(Qt::UserRole + 2).toInt();
            if (idx < 0 || idx >= (int)st.discAssets.size()) return;
            const auto& asset = st.discAssets[idx];
            withGL([&] { LoadPreviewPlm(st, asset, subIdx); });
            if (subIdx >= 0 && subIdx < (int)st.mvSubModels.size()) {
                QString base = QString::fromStdString(asset.name);
                int sl = base.lastIndexOf('\\');
                if (sl >= 0) base = base.mid(sl + 1);
                int dot = base.lastIndexOf('.');
                if (dot >= 0) base = base.left(dot);
                st.mvAssetName = (base + "/" + QString::fromStdString(st.mvSubModels[subIdx])).toStdString();
            }
        } else {
            if (idx < 0 || idx >= (int)st.discAssets.size()) return;
            withGL([&] { LoadPreviewPlm(st, st.discAssets[idx]); });
        }
        refreshModelViewer();
        if (modelViewer) modelViewer->update();
    });
    QObject::connect(mvLitChk, &QCheckBox::toggled, win, [this](bool v) { if (!m_updating) { st.mvLit = v; if (modelViewer) modelViewer->update(); } });
    QObject::connect(mvWireChk, &QCheckBox::toggled, win, [this](bool v) { if (!m_updating) { st.mvWire = v; if (modelViewer) modelViewer->update(); } });
    QObject::connect(mvSkelChk, &QCheckBox::toggled, win, [this](bool v) { if (!m_updating) { st.mvShowSkel = v; if (modelViewer) modelViewer->update(); } });
    QObject::connect(mvSpinChk, &QCheckBox::toggled, win, [this](bool v) { if (!m_updating) st.mvSpin = v; });
    QObject::connect(resetViewBtn, &QPushButton::clicked, win, [this] { st.mvYaw = 0.5f; st.mvPitch = 0.25f; if (modelViewer) modelViewer->update(); });
    QObject::connect(mvPlayBtn, &QPushButton::clicked, win, [this] {
        st.mvAnimPlaying = !st.mvAnimPlaying;
        if (mvPlayBtn) mvPlayBtn->setText(st.mvAnimPlaying ? "Pause" : "Play");
    });
    QObject::connect(mvAnmCombo, QOverload<int>::of(&QComboBox::activated), win, [this](int ci) {
        if (m_updating || ci < 0) return;
        std::string anmPath = mvAnmCombo->itemData(ci).toString().toStdString();
        for (const auto& cd : kCharaList) {
            if (st.mvCharaName == cd.name) {
                withGL([&] { LoadPreviewChara(st, cd, anmPath); });
                break;
            }
        }
        refreshModelViewer();
        if (modelViewer) modelViewer->update();
    });
    QObject::connect(mvSubCombo, QOverload<int>::of(&QComboBox::activated), win, [this](int ci) {
        if (m_updating || ci < 0) return;
        int sub = mvSubCombo->itemData(ci).toInt();
        withGL([&] { LoadPreviewPlm(st, st.mvCurrentAsset, sub); });
        refreshModelViewer();
        if (modelViewer) modelViewer->update();
    });
    QObject::connect(mvKfSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [this](double v) {
        if (m_updating) return;
        st.mvAnimTime = (float)v;
        EvalCharaPose(st, false);
        if (modelViewer) modelViewer->update();
    });
    QObject::connect(mvFpsSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), win, [this](double v) {
        if (!m_updating) st.mvAnimFps = (float)v;
    });
    QObject::connect(placeBtn, &QPushButton::clicked, win, [this] {
        if (st.mvAssetName.empty()) return;
        PushUndo(st);
        if (st.mvIsChara) {
            EditorObject eo;
            eo.id = st.mvCharaName;
            eo.kind = "spawn";
            eo.chara = st.mvCharaName;
            eo.pos[0] = st.camPos[0]; eo.pos[1] = 0.0f; eo.pos[2] = st.camPos[2];
            st.objects.push_back(eo);
        } else {
            std::string modelName = st.mvAssetName;
            if (!st.mvSubModels.empty()) {
                int pick = (st.mvSelectedSubIdx >= 0 && st.mvSelectedSubIdx < (int)st.mvSubModels.size()) ? st.mvSelectedSubIdx : 0;
                modelName = st.mvSubModels[pick];
            }
            std::string objKind = "model";
            if (!st.mvVerts.empty() && !st.mvTris.empty()) {
                EditorState::ModMesh mm;
                mm.name = modelName;
                mm.verts = st.mvVerts;
                mm.tris = st.mvTris;
                // Re-center vertices around local X/Z center and bottom Y so the gizmo
                // sits right on the prop and Place at Camera lands cleanly on the ground.
                float minY = mm.verts[0].y;
                for (const auto& v : mm.verts) minY = std::min(minY, v.y);
                for (auto& v : mm.verts) {
                    v.x -= st.mvCenter[0];
                    v.y -= minY;
                    v.z -= st.mvCenter[2];
                }
                if (SaveModMesh(st, mm)) {
                    objKind = "mesh";
                }
                st.modelMeshCache[modelName] = { mm.verts, mm.tris };
                st.modelMeshTried[modelName] = true;
            }
            st.objects.push_back({modelName, objKind, {st.camPos[0], 0.0f, st.camPos[2]}, {0, 0, 0}, {1, 1, 1}});
        }
        st.selectedIdx = (int)st.objects.size() - 1;
        st.unsaved = true;
        refreshAll();
    });
    return w;
}

void EditorApp::refreshModelViewer() {
    if (!mvList) return;
    bool prev = m_updating;
    m_updating = true;
    if (mvFilterEdit) {
        QSignalBlocker b(mvFilterEdit);
        if (mvFilterEdit->text() != QString::fromUtf8(st.mvFilter)) mvFilterEdit->setText(QString::fromUtf8(st.mvFilter));
    }
    if (mvTabCombo) { QSignalBlocker b(mvTabCombo); mvTabCombo->setCurrentIndex(st.mvTab); }
    int mvFolder = mvFolderCombo ? mvFolderCombo->currentIndex() : 0;
    static const char* mvFolders[] = { "Every folder", "\\CHARA\\", "\\ANIM\\", "\\ITEM\\", "\\BG\\" };
    {
        QSignalBlocker b(mvList);
        mvList->clear();
        if (st.mvTab == 0 || st.mvTab == 1) {
            if (mvFolder == 0 || mvFolder == 1 || mvFolder == 2) {
                for (int ci = 0; ci < (int)(sizeof(kCharaList) / sizeof(kCharaList[0])); ++ci) {
                    const CharaDef& cd = kCharaList[ci];
                    QString display = QString("chara %1").arg(QString::fromUtf8(cd.name));
                    if (st.mvFilter[0] && display.indexOf(QString::fromUtf8(st.mvFilter), 0, Qt::CaseInsensitive) < 0) continue;
                    auto* it = new QListWidgetItem(display);
                    it->setData(Qt::UserRole, 0);
                    it->setData(Qt::UserRole + 1, ci);
                    mvList->addItem(it);
                    if (st.mvIsChara && st.mvCharaName == cd.name) mvList->setCurrentItem(it);
                }
            }
        }
        if (st.mvTab == 0 || st.mvTab == 2) {
            for (int ai = 0; ai < (int)st.discAssets.size(); ++ai) {
                const auto& a = st.discAssets[ai];
                bool isPlm = (a.name.size() >= 4 && a.name.substr(a.name.size() - 4) == ".PLM");
                bool isIpd = (a.name.size() >= 4 && a.name.substr(a.name.size() - 4) == ".IPD");
                if (!isPlm && !isIpd) continue;
                if (mvFolder > 0 && mvFolder < 5 && a.name.rfind(mvFolders[mvFolder], 0) != 0) continue;
                QString display = QString("model %1").arg(QString::fromStdString(a.name));
                if (st.mvFilter[0] && display.indexOf(QString::fromUtf8(st.mvFilter), 0, Qt::CaseInsensitive) < 0) continue;
                auto* it = new QListWidgetItem(display);
                it->setData(Qt::UserRole, 1);
                it->setData(Qt::UserRole + 1, ai);
                mvList->addItem(it);
                if (!st.mvIsChara && st.mvAssetName == a.name) mvList->setCurrentItem(it);
            }
        }
        if (st.mvTab == 0 || st.mvTab == 3) {
            struct CatalogProp { std::string label; int assetIdx; int subIdx; std::string assetName; };
            static std::vector<CatalogProp> s_propCatalog;
            static size_t s_propDiscCount = 0;
            if (s_propDiscCount != st.discAssets.size()) {
                s_propCatalog.clear();
                s_propDiscCount = st.discAssets.size();
                for (int ai = 0; ai < (int)st.discAssets.size(); ++ai) {
                    const auto& a = st.discAssets[ai];
                    bool isPlm = (a.name.size() >= 4 && a.name.substr(a.name.size() - 4) == ".PLM");
                    bool isIpd = (a.name.size() >= 4 && a.name.substr(a.name.size() - 4) == ".IPD");
                    if (!isPlm && !isIpd) continue;
                    std::vector<u8> raw;
                    if (!ReadFileFromBin(a.fileIdx, raw) || raw.size() < 20) continue;
                    size_t lmBase = 0;
                    if (raw[0] == 0x14) lmBase = *(const u32*)(raw.data() + 4);
                    if (lmBase + 20 > raw.size() || raw[lmBase] != 0x30 || raw[lmBase + 1] != 0x06) continue;
                    std::string base = a.name;
                    auto sl = base.find_last_of('\\');
                    if (sl != std::string::npos) base = base.substr(sl + 1);
                    auto dot = base.find_last_of('.');
                    if (dot != std::string::npos) base = base.substr(0, dot);
                    u8 mc = raw[lmBase + 8];
                    u32 mOffBase = (u32)lmBase + *(const u32*)(raw.data() + lmBase + 12);
                    for (u8 i = 0; i < mc; ++i) {
                        size_t mo = (size_t)mOffBase + (size_t)i * 16;
                        if (mo + 8 > raw.size()) break;
                        char nm[9];
                        std::memcpy(nm, raw.data() + mo, 8);
                        nm[8] = '\0';
                        for (int k = 7; k >= 0 && (nm[k] == ' ' || nm[k] == '\0'); --k) nm[k] = '\0';
                        std::string sub = nm[0] ? nm : ("model_" + std::to_string(i));
                        s_propCatalog.push_back({ base + "/" + sub, ai, (int)i, a.name });
                    }
                }
            }
            QString filt = QString::fromUtf8(st.mvFilter);
            for (const auto& p : s_propCatalog) {
                if (mvFolder > 0 && mvFolder < 5 && p.assetName.rfind(mvFolders[mvFolder], 0) != 0) continue;
                QString display = QString::fromStdString(p.label);
                if (!filt.isEmpty() && display.indexOf(filt, 0, Qt::CaseInsensitive) < 0) continue;
                auto* it = new QListWidgetItem(display);
                it->setData(Qt::UserRole, 2);
                it->setData(Qt::UserRole + 1, p.assetIdx);
                it->setData(Qt::UserRole + 2, p.subIdx);
                mvList->addItem(it);
                if (!st.mvIsChara && st.mvAssetName == p.label) mvList->setCurrentItem(it);
            }
        }
    }
    if (mvInfoLabel) {
        if (!st.mvAssetName.empty())
            mvInfoLabel->setText(QString("%1 (%2 verts, %3 tris)").arg(QString::fromStdString(st.mvAssetName)).arg(st.mvVerts.size()).arg(st.mvTris.size()));
        else
            mvInfoLabel->setText("Pick a character or model (.PLM / .IPD) from the list.");
    }
    if (mvLitChk) { QSignalBlocker b(mvLitChk); mvLitChk->setChecked(st.mvLit); }
    if (mvWireChk) { QSignalBlocker b(mvWireChk); mvWireChk->setChecked(st.mvWire); }
    if (mvSkelChk) { QSignalBlocker b(mvSkelChk); mvSkelChk->setChecked(st.mvShowSkel); mvSkelChk->setVisible(st.mvIsChara); }
    if (mvSpinChk) { QSignalBlocker b(mvSpinChk); mvSpinChk->setChecked(st.mvSpin); }
    if (mvPlayBtn) mvPlayBtn->setText(st.mvAnimPlaying ? "Pause" : "Play");
    if (mvAnmCombo) {
        QSignalBlocker b(mvAnmCombo);
        mvAnmCombo->clear();
        if (st.mvIsChara && !st.mvCharaAnms.empty()) {
            for (const auto& anmP : st.mvCharaAnms) mvAnmCombo->addItem(QString::fromStdString(anmP), QString::fromStdString(anmP));
            int cur = mvAnmCombo->findData(QString::fromStdString(st.mvCharaAnmPath));
            if (cur >= 0) mvAnmCombo->setCurrentIndex(cur);
            mvAnmCombo->setVisible(true);
        } else {
            mvAnmCombo->setVisible(false);
        }
    }
    if (mvSubCombo) {
        QSignalBlocker b(mvSubCombo);
        mvSubCombo->clear();
        if (!st.mvIsChara && !st.mvSubModels.empty()) {
            mvSubCombo->addItem("All sub-models", -1);
            for (int si = 0; si < (int)st.mvSubModels.size(); ++si) mvSubCombo->addItem(QString::fromStdString(st.mvSubModels[si]), si);
            int cur = mvSubCombo->findData(st.mvSelectedSubIdx);
            if (cur >= 0) mvSubCombo->setCurrentIndex(cur);
            mvSubCombo->setVisible(true);
        } else {
            mvSubCombo->setVisible(false);
        }
    }
    bool hasAnims = st.mvIsChara && st.mvAnimKeyframeCount > 0;
    if (mvKfSpin) {
        QSignalBlocker b(mvKfSpin);
        mvKfSpin->setVisible(hasAnims);
        mvKfSpin->setRange(0.0, (double)std::max(0, st.mvAnimKeyframeCount - 1));
        mvKfSpin->setValue(st.mvAnimTime);
    }
    if (mvFpsSpin) {
        QSignalBlocker b(mvFpsSpin);
        mvFpsSpin->setVisible(hasAnims);
        mvFpsSpin->setValue(st.mvAnimFps);
    }
    if (mvPlayBtn) mvPlayBtn->setVisible(st.mvIsChara);
    m_updating = prev;
}

// ---------------------------------------------------------------------------
static void App_RefreshAll(EditorApp* app) { if (app) app->refreshAll(); }
static void App_ShowHelp(EditorApp* app) { if (app) app->showHelp(); }
static void App_RenameSelectedObject(EditorApp* app) { if (app) app->renameSelectedObject(); }
static void App_UpdateStatus(EditorApp* app) { if (app) app->updateStatus(); }

// Entry point
// ---------------------------------------------------------------------------
int main(int argc, char** argv) {
    QSurfaceFormat fmt;
    fmt.setRenderableType(QSurfaceFormat::OpenGL);
    fmt.setProfile(QSurfaceFormat::CompatibilityProfile);
    fmt.setVersion(2, 1);
    fmt.setDepthBufferSize(24);
    fmt.setStencilBufferSize(8);
    fmt.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
    QSurfaceFormat::setDefaultFormat(fmt);
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    QCoreApplication::setAttribute(Qt::AA_UseDesktopOpenGL);

    QApplication qapp(argc, argv);
    QApplication::setStyle(QStyleFactory::create("Fusion"));
    qapp.setStyleSheet(DarkStyleSheet());
    QApplication::setApplicationName("Silent Hill Editor");

    std::string mapArg, modArg;
    QStringList args = QCoreApplication::arguments();
    for (int i = 1; i < args.size(); ++i) {
        if (args[i] == "--map" && i + 1 < args.size()) mapArg = args[++i].toStdString();
        else if (args[i] == "--mod" && i + 1 < args.size()) modArg = args[++i].toStdString();
    }

    EditorApp app;
    if (!mapArg.empty()) app.st.currentMap = mapArg;
    if (!modArg.empty()) app.st.currentMod = modArg;

    LoadMapAssetsFromDisc(app.st);
    LoadCamZonesFromSource(app.st);
    LoadModObjects(app.st);
    ScanModMeshes(app.st);
#ifdef _WIN32
    McpStart();
#endif

    auto* win = new QMainWindow;
    app.win = win;
    win->setWindowTitle("Silent Hill Editor");
    win->resize(1600, 950);
    app.viewport = new ViewportWidget(win);
    app.viewport->st = &app.st;
    app.viewport->app = &app;
    win->setCentralWidget(app.viewport);
    app.buildMenus();
    app.buildToolbars();
    app.buildDocks();

    app.statusLabel = new QLabel(win);
    app.statusLabel->setStyleSheet("color:#ffc640;");
    app.hintLabel = new QLabel(win);
    app.hintLabel->setStyleSheet("color:#8a93a3;");
    app.rightLabel = new QLabel(win);
    app.rightLabel->setStyleSheet("color:#8a93a3;");
    win->statusBar()->addWidget(app.statusLabel);
    win->statusBar()->addWidget(app.hintLabel, 1);
    win->statusBar()->addPermanentWidget(app.rightLabel);

    {
        QSettings s("SilentHillPC", "MapEditor");
        QByteArray stt = s.value("ui/state").toByteArray();
        QByteArray geo = s.value("ui/geometry").toByteArray();
        if (!stt.isEmpty()) win->restoreState(stt);
        if (!geo.isEmpty()) win->restoreGeometry(geo);
    }

    app.viewport->onFirstFrame = [&app] {
        LoadFullMap(app.st, GetMapIpdPrefix(app.st.currentMap));
        app.refreshAll();
    };
    win->show();
    if (app.dockModelViewer) {
        QSettings s("SilentHillPC", "MapEditor");
        if (!s.contains("ui/state"))
            win->resizeDocks({ app.dockModelViewer }, { 260 }, Qt::Vertical);
    }
    app.clock.start();
    app.lastNs = 0;
    app.timer = new QTimer(win);
    QObject::connect(app.timer, &QTimer::timeout, win, [&app] { app.tick(); });
    app.timer->start(16);
    app.refreshAll();
    int rc = qapp.exec();
#ifdef _WIN32
    McpStop();
#endif
    delete win;
    return rc;
}

