#include "GifObjectEmitter.hpp"
#include "GifImportPipeline.hpp"
#include "GifMotionPlanner.hpp"
#include "GifPrimitiveSerializer.hpp"
#include "GifSvgImporter.hpp"
#include "OpenVectorBootstrap.hpp"
#include "OpenVectorRunner.hpp"

#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../utils/ThreadTracker.hpp"
#include "../../collab-editor/CollabManager.hpp"

#include <Geode/binding/ColorAction.hpp>
#include <Geode/binding/EditorUI.hpp>
#include <Geode/binding/EffectGameObject.hpp>
#include <Geode/binding/GJEffectManager.hpp>
#include <Geode/binding/GJGradientLayer.hpp>
#include <Geode/binding/GameObject.hpp>
#include <Geode/binding/GradientTriggerObject.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/binding/LevelSettingsObject.hpp>
#include <Geode/utils/general.hpp>
#include <fmt/format.h>

#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

using namespace geode::prelude;

namespace paimon::gifimport {

using paimon::loc::tx;

namespace {

constexpr int kAlphaTrigger = 1007;
constexpr int kSpawnTrigger = 1268;
constexpr int kMoveTrigger = 901;

struct PreparedImport {
    std::string payload;
    std::vector<int> channels;
    std::vector<int> groups;
    std::size_t objects = 0;
};

// weakref's pool is main-thread-only, so the worker hands back plain c++ state.
struct AsyncProgress {
    std::atomic<float> value{0.f};
    std::atomic<int> stage{static_cast<int>(BuildStage::Preparing)};
    std::atomic<int> pass{0};
    std::atomic<int> passes{0};
    std::atomic<bool> vectorizing{false};
    std::atomic<int> vecDone{0};
    std::atomic<int> vecTotal{0};
    std::mutex mutex;
    std::optional<BuildResult> result;
};

void appendGroups(std::string& save, int group) {
    if (group > 0) save += fmt::format(",57,{}", group);
}

void appendPrimitive(
    std::string& payload,
    Primitive const& object,
    ShapeTable const& shapes,
    std::vector<PlanStamp> const& stamps,
    std::vector<int> const& colors,
    float pixelSize,
    CCPoint origin,
    int imageHeight,
    int group,
    bool layered,
    int zLayer,
    int backdropZLayer
) {
    auto const* stamp = object.kind == PrimitiveKind::Stamp && object.stamp < stamps.size()
        ? &stamps[object.stamp] : nullptr;
    PrimitiveStyle const style{shapes[shapeIndex(object.kind)],
        colors[std::min<std::size_t>(object.color, colors.size() - 1)], stamp};
    PrimitivePlacement const placement{pixelSize, origin.x, origin.y, imageHeight,
        group, layered, zLayer, backdropZLayer};
    appendSerializedPrimitive(payload, object, style, placement);
}

void appendAlpha(
    std::string& payload,
    float x,
    float y,
    int target,
    bool visible,
    int eventGroup
) {
    payload += fmt::format(
        "1,{},2,{:.3f},3,{:.3f},10,0,35,{},51,{},87,1",
        kAlphaTrigger, x, y, visible ? 1 : 0, target
    );
    if (eventGroup > 0) payload += ",62,1";
    appendGroups(payload, eventGroup);
    payload += ';';
}

void appendSpawn(
    std::string& payload,
    float x,
    float y,
    int target,
    float delay,
    int eventGroup
) {
    payload += fmt::format(
        "1,{},2,{:.3f},3,{:.3f},51,{},63,{:.3f},87,1",
        kSpawnTrigger, x, y, target, delay
    );
    if (eventGroup > 0) payload += ",62,1";
    appendGroups(payload, eventGroup);
    payload += ';';
}

void appendMove(
    std::string& payload,
    float x,
    float y,
    int target,
    float offsetX,
    float offsetY,
    float duration,
    int eventGroup
) {
    payload += fmt::format(
        "1,{},2,{:.3f},3,{:.3f},10,{:.3f},28,{:.3f},29,{:.3f},30,0,51,{},87,1",
        kMoveTrigger, x, y, duration, offsetX, offsetY, target
    );
    if (eventGroup > 0) payload += ",62,1";
    appendGroups(payload, eventGroup);
    payload += ';';
}

bool gradientBaseIsTop() {
    if (auto* probe = GJGradientLayer::create()) {
        return probe->getVector().y <= 0.f;
    }
    return true;
}

std::vector<int> freeGradientIDs(LevelEditorLayer* editor, std::size_t count) {
    std::vector<int> ids;
    ids.reserve(count);
    std::unordered_set<int> excluded;
    for (std::size_t i = 0; i < count; ++i) {
        int const id = editor->getNextFreeGradientID(excluded);
        if (id <= 0 || id > 999) break;
        ids.push_back(id);
        excluded.insert(id);
    }
    if (ids.size() < count) {
        std::unordered_set<int> usedNegative;
        if (editor->m_objects) {
            for (auto* item : CCArrayExt<CCObject*>(editor->m_objects)) {
                if (auto* grad = typeinfo_cast<GradientTriggerObject*>(item)) {
                    if (grad->m_gradientID < 0) usedNegative.insert(grad->m_gradientID);
                }
            }
        }
        int neg = -1;
        while (ids.size() < count && neg > -100000) {
            if (!usedNegative.count(neg)) ids.push_back(neg);
            --neg;
        }
    }
    return ids;
}

std::vector<int> freeColorChannels(GJEffectManager* effects, std::size_t count) {
    std::vector<int> channels;
    channels.reserve(count);
    for (int id = 1; id <= 999 && channels.size() < count; ++id) {
        if (!effects->colorExists(id)) channels.push_back(id);
    }
    return channels;
}

std::vector<int> freeGroups(LevelEditorLayer* editor, std::size_t count) {
    std::vector<int> groups;
    groups.reserve(count);
    std::unordered_set<int> excluded;
    for (std::size_t i = 0; i < count; ++i) {
        int const id = editor->getNextFreeGroupID(excluded);
        if (id <= 0 || id > 9999) break;
        groups.push_back(id);
        excluded.insert(id);
    }
    return groups;
}

void removeColors(GJEffectManager* effects, std::vector<int> const& channels) {
    for (int channel : channels) effects->removeColorAction(channel);
}

bool measureShape(LevelEditorLayer* editor, ObjectShape& shape) {
    auto* probe = editor->createObject(shape.id, {-10000.f, -10000.f}, true);
    if (!probe) return false;
    bool const valid = probe->m_isSolidColorBlock || probe->canChangeMainColor();
    auto const size = probe->getContentSize();
    shape.zLayer = static_cast<int>(probe->m_defaultZLayer);
    editor->removeObject(probe, true);
    if (!valid) return false;
    if (size.width > 4.f && size.width < 240.f && size.height > 4.f && size.height < 240.f) {
        shape.width = size.width;
        shape.height = size.height;
    }
    return true;
}

// z order applies within one layer; mixed defaults must use the square layer.
int sharedZLayer(ShapeTable const& shapes, bool stamped) {
    int const block = shapes[shapeIndex(PrimitiveKind::Block)].zLayer;
    if (stamped) return block != 0 ? block : static_cast<int>(ZLayer::B1);
    for (auto kind : {PrimitiveKind::Stroke, PrimitiveKind::Circle,
                      PrimitiveKind::Triangle, PrimitiveKind::WideTriangle}) {
        if (shapes[shapeIndex(kind)].zLayer == block) continue;
        return block != 0 ? block : static_cast<int>(ZLayer::B1);
    }
    return 0;
}

// gd saves move in its own units, not pixels. instead of trusting the constant,
// a probe trigger with a known value asks the game itself what it translated to.
float moveUnitScale(LevelEditorLayer* editor) {
    float scale = 3.f;
    auto* created = editor->createObjectsFromString(
        fmt::format("1,{},2,-10000,3,-10000,28,100,29,0;", kMoveTrigger), true, true);
    if (!created) return scale;
    for (auto* item : CCArrayExt<CCObject*>(created)) {
        if (auto* trigger = typeinfo_cast<EffectGameObject*>(item)) {
            float const offset = trigger->m_moveOffset.x;
            if (offset > 1.f && offset < 100000.f) scale = offset / 100.f;
        }
        if (auto* object = typeinfo_cast<GameObject*>(item)) {
            editor->removeObject(object, true);
        }
    }
    return scale;
}

bool resolveShapes(LevelEditorLayer* editor, ImportMode mode, ShapeTable& shapes) {
    if (!measureShape(editor, shapes[shapeIndex(PrimitiveKind::Block)])) return false;
    shapes[shapeIndex(PrimitiveKind::Stroke)] = shapes[shapeIndex(PrimitiveKind::Block)];
    shapes[shapeIndex(PrimitiveKind::Glow)] = shapes[shapeIndex(PrimitiveKind::Block)];
    if (mode == ImportMode::Blocks || usesSoftGeometry(mode) || usesGradientMesh(mode)) return true;

    for (auto kind : {PrimitiveKind::Circle, PrimitiveKind::Triangle,
                      PrimitiveKind::WideTriangle}) {
        auto& shape = shapes[shapeIndex(kind)];
        if (measureShape(editor, shape)) continue;
        return false;
    }
    return true;
}

// the relaxed library accepts untintable decoration; reject it before applying palette colors.
void verifySoftStamps(LevelEditorLayer* editor, ImportPlan const& plan) {
    if (!usesSoftGeometry(plan.mode) || plan.stamps.empty()) return;
    if (plan.glowPaletteStart != 0) {
        log::warn("[GifImport] Soft mode without glow palette start; blending may be off.");
    }
    std::unordered_set<int> seen;
    for (auto const& stamp : plan.stamps) {
        if (stamp.objectId <= 0 || !seen.insert(stamp.objectId).second) continue;
        auto* probe = editor->createObject(stamp.objectId, {-10000.f, -10000.f}, true);
        if (!probe) {
            log::warn("[GifImport] Soft stamp {} no longer spawns; import may show gaps.",
                stamp.objectId);
            continue;
        }
        bool const tintable =
            probe->m_isSolidColorBlock || probe->canChangeMainColor();
        if (!tintable) {
            log::warn("[GifImport] Soft stamp {} ignores tint; its cells keep the editor color.",
                stamp.objectId);
        }
        if (stamp.analyticFallback) {
            log::info("[GifImport] Fallback stamp {} emits with blending at glowOpacity {}.",
                stamp.objectId, plan.glowOpacity);
        }
        editor->removeObject(probe, true);
    }
}

Result<PreparedImport> prepareImport(
    EditorUI* ui,
    ImportPlan const& plan,
    Options const& options,
    CCPoint origin
) {
    if (!paimon::modules::isEnabled("paimbnails.gifimport.editor")) {
        return Err(tx("El modulo GIF a Objetos esta desactivado.", "The GIF to Objects module is disabled."));
    }
    if (plan.mode == ImportMode::Render &&
        !paimon::modules::isEnabled("paimbnails.gifrender.editor")) {
        return Err(tx("El submodulo Render esta desactivado.", "The Render submodule is disabled."));
    }
    if (!ui || !ui->m_editorLayer) return Err(tx("El editor ya no esta disponible.", "The editor is no longer available."));
    if (plan.palette.empty() || plan.totalObjects == 0) {
        return Err(tx("El plan no contiene objetos.", "The plan contains no objects."));
    }

    auto* editor = ui->m_editorLayer;
    auto* settings = editor->m_levelSettings;
    auto* effects = settings ? settings->m_effectManager : nullptr;
    if (!effects) return Err(tx("No se pudo acceder a los colores del nivel.", "Could not access level colors."));

    auto& collab = paimon::collab::CollabManager::get();
    if (collab.connected() && !collab.canEditObjects()) {
        return Err(tx("La sesion Collab esta en modo solo lectura.", "The Collab session is in read-only mode."));
    }
    if (collab.connected() && !collab.clientCanEditColors()) {
        return Err(tx("El host no permite editar los canales de color.", "The host does not allow editing color channels."));
    }

    auto shapes = defaultShapes();
    if (!resolveShapes(editor, plan.mode, shapes)) {
        return Err(tx("Esta version de GD no expone las figuras de color esperadas.", "This GD version does not expose the expected color shapes."));
    }
    verifySoftStamps(editor, plan);

    auto channels = freeColorChannels(effects, plan.palette.size());
    if (channels.size() != plan.palette.size()) {
        return Err(tx("No hay suficientes canales de color libres (1-999).", "Not enough free color channels (1-999)."));
    }

    if (!plan.gradientPatches.empty()) {
        bool const hasAnim = plan.animated() && std::any_of(
            plan.gradientPatches.begin(), plan.gradientPatches.end(),
            [](GradientPatch const& p) { return p.frame >= 0; });
        std::size_t const eventGroupCount = hasAnim
            ? animationEventGroupCount(plan.frames.size(), options.loop)
            : 0;
        std::size_t const groupCount = plan.gradientVertices.size() + eventGroupCount;
        auto groups = freeGroups(editor, groupCount);
        if (groups.size() != groupCount) {
            return Err(tx("No hay suficientes grupos libres para construir la malla VertX.", "Not enough free groups to build the VertX mesh."));
        }

        std::uint32_t maxSlot = 0;
        for (auto const& patch : plan.gradientPatches) {
            maxSlot = std::max(maxSlot, patch.slot);
        }
        auto gradientIDs = freeGradientIDs(editor, static_cast<std::size_t>(maxSlot) + 1);
        if (gradientIDs.size() <= maxSlot) {
            return Err(tx("No hay suficientes Gradient IDs libres para VertX.", "Not enough free Gradient IDs for VertX."));
        }

        std::vector<int> vertexGroups(
            groups.begin(),
            groups.begin() + static_cast<std::ptrdiff_t>(plan.gradientVertices.size()));
        std::vector<int> eventGroups(
            groups.begin() + static_cast<std::ptrdiff_t>(plan.gradientVertices.size()),
            groups.end());

        int const blockId = shapes[shapeIndex(PrimitiveKind::Block)].id;
        int const anchorChannel = plan.transparentPaletteIndex >= 0 &&
            static_cast<std::size_t>(plan.transparentPaletteIndex) < channels.size()
            ? channels[static_cast<std::size_t>(plan.transparentPaletteIndex)]
            : channels[0];
        bool const baseIsTop = gradientBaseIsTop();

        std::string payload;
        payload.reserve(plan.totalObjects * 112);

        for (std::size_t i = 0; i < plan.gradientVertices.size(); ++i) {
            auto const& v = plan.gradientVertices[i];
            float const wx = origin.x + v.x * options.pixelSize;
            float const wy = origin.y + (static_cast<float>(plan.height) - v.y) * options.pixelSize;
            appendSerializedGradientAnchor(payload, wx, wy, blockId, anchorChannel, vertexGroups[i]);
        }

        // Stack all initial/static 2903 triggers at the exact same X before the art
        // so all gradients activate simultaneously on the same frame.
        float const triggerBaseX = std::max(0.f, origin.x - 360.f);
        float const triggerBaseY = origin.y - 45.f;
        std::size_t initIdx = 0;
        std::size_t animIdx = 0;

        auto eventGroupForFrame = [&](std::size_t frame) {
            return options.loop ? eventGroups[frame] : eventGroups[frame - 1];
        };

        auto nextInitPos = [&]() {
            float const y = triggerBaseY - static_cast<float>(initIdx++) * 6.f;
            return CCPoint{triggerBaseX, y};
        };

        auto nextAnimPos = [&]() {
            CCPoint const pos{
                origin.x + static_cast<float>(animIdx % 24) * 8.f,
                triggerBaseY - static_cast<float>(animIdx / 24) * 8.f
            };
            ++animIdx;
            return pos;
        };

        for (auto const& patch : plan.gradientPatches) {
            int const gid = gradientIDs[patch.slot];
            auto emitPatchTrigger = [&](float tx, float ty, int evGroup) {
                if (patch.disable) {
                    appendSerializedGradientDisable(payload, tx, ty, gid, evGroup);
                    return;
                }
                int const topChan = channels[std::min<std::size_t>(patch.topColor, channels.size() - 1)];
                int const botChan = channels[std::min<std::size_t>(patch.bottomColor, channels.size() - 1)];
                int const baseChan = baseIsTop ? topChan : botChan;
                int const detailChan = baseIsTop ? botChan : topChan;
                int const blG = vertexGroups[patch.bl];
                int const brG = vertexGroups[patch.br];
                int const tlG = vertexGroups[patch.tl];
                int const trG = vertexGroups[patch.tr];
                appendSerializedGradientTrigger(
                    payload, tx, ty, gid, baseChan, detailChan,
                    blG, brG, tlG, trG, patch.blend, patch.triggerLayer, evGroup);
            };

            if (patch.frame < 0) {
                auto const p = nextInitPos();
                emitPatchTrigger(p.x, p.y, 0);
            } else if (patch.frame == 0) {
                auto const p = nextInitPos();
                emitPatchTrigger(p.x, p.y, 0);
                if (hasAnim && options.loop) {
                    auto const ap = nextAnimPos();
                    emitPatchTrigger(ap.x, ap.y, eventGroupForFrame(0));
                }
            } else if (hasAnim) {
                auto const ap = nextAnimPos();
                emitPatchTrigger(ap.x, ap.y, eventGroupForFrame(static_cast<std::size_t>(patch.frame)));
            }
        }

        if (hasAnim) {
            float const startX = std::max(15.f, origin.x - 90.f);
            appendSpawn(
                payload, startX, triggerBaseY, eventGroupForFrame(1),
                std::max(plan.frames.front().delayMs, 10) / 1000.f, 0);
            std::size_t const firstTransition = options.loop ? 0 : 1;
            for (std::size_t frame = firstTransition; frame < plan.frames.size(); ++frame) {
                int const eventGroup = eventGroupForFrame(frame);
                bool const hasNext = frame + 1 < plan.frames.size();
                if (hasNext || options.loop) {
                    std::size_t const next = hasNext ? frame + 1 : 0;
                    auto const position = nextAnimPos();
                    appendSpawn(
                        payload, position.x, position.y, eventGroupForFrame(next),
                        std::max(plan.frames[frame].delayMs, 10) / 1000.f, eventGroup);
                }
            }
        }

        if (static_cast<std::size_t>(std::count(payload.begin(), payload.end(), ';')) !=
            plan.totalObjects) {
            return Err(tx("El plan VertX genero una cantidad de objetos inconsistente.", "The VertX plan generated an inconsistent object count."));
        }
        log::info("[GifImport] VertX 2903 mesh: {} gradients, {} anchors, {} unique IDs.",
            plan.gradientObjects, plan.anchorObjects, gradientIDs.size());
        return Ok(PreparedImport{
            std::move(payload), std::move(channels), std::move(groups), plan.totalObjects});
    }

    bool const hasAnimation =
        plan.animated() && (!plan.tracks.empty() || !plan.motionTracks.empty());
    std::size_t const eventGroupCount = hasAnimation
        ? animationEventGroupCount(plan.frames.size(), options.loop)
        : 0;
    std::size_t const groupCount = hasAnimation
        ? plan.tracks.size() + plan.motionTracks.size() + eventGroupCount
        : 0;
    auto groups = freeGroups(editor, groupCount);
    if (groups.size() != groupCount) {
        return Err(tx("No hay suficientes grupos libres para animar el GIF.", "Not enough free groups to animate the GIF."));
    }

    std::vector<int> stateGroups;
    std::vector<int> motionGroups;
    std::vector<int> eventGroups;
    if (hasAnimation) {
        auto const states = static_cast<std::ptrdiff_t>(plan.tracks.size());
        auto const motions = static_cast<std::ptrdiff_t>(plan.motionTracks.size());
        stateGroups.assign(groups.begin(), groups.begin() + states);
        motionGroups.assign(groups.begin() + states, groups.begin() + states + motions);
        eventGroups.assign(groups.begin() + states + motions, groups.end());
    }

    float const moveScale = plan.motionTracks.empty() ? 3.f : moveUnitScale(editor);

    bool const layered = usesPaintGeometry(plan.mode) || usesSoftGeometry(plan.mode);
    int const zLayer = plan.mode == ImportMode::Blur
        ? static_cast<int>(ZLayer::T1)
        : layered ? (sharedZLayer(shapes, !plan.stamps.empty()) != 0
            ? sharedZLayer(shapes, !plan.stamps.empty())
            : static_cast<int>(ZLayer::B3)) : 0;
    int const backdropZLayer = plan.mode == ImportMode::Blur
        ? static_cast<int>(ZLayer::B2) : 0;
    std::string payload;
    payload.reserve(plan.totalObjects * 112);
    for (auto const& object : plan.staticObjects) {
        appendPrimitive(
            payload, object, shapes, plan.stamps, channels, options.pixelSize, origin,
            plan.height, 0, layered, zLayer, backdropZLayer);
    }
    for (std::size_t i = 0; i < plan.tracks.size(); ++i) {
        for (auto const& object : plan.tracks[i].objects) {
            appendPrimitive(
                payload, object, shapes, plan.stamps, channels, options.pixelSize, origin,
                plan.height, stateGroups[i], layered, zLayer, backdropZLayer);
        }
    }
    for (std::size_t i = 0; i < plan.motionTracks.size(); ++i) {
        for (auto const& object : plan.motionTracks[i].objects) {
            appendPrimitive(
                payload, object, shapes, plan.stamps, channels, options.pixelSize, origin,
                plan.height, motionGroups[i], layered, zLayer, backdropZLayer);
        }
    }

    if (hasAnimation) {
        float const triggerY = origin.y - 45.f;
        float const startX = std::max(15.f, origin.x - 90.f);
        std::size_t triggerIndex = 0;
        auto triggerPosition = [&] {
            CCPoint const position{
                origin.x + static_cast<float>(triggerIndex % 24) * 8.f,
                triggerY - static_cast<float>(triggerIndex / 24) * 8.f
            };
            ++triggerIndex;
            return position;
        };

        for (std::size_t i = 0; i < plan.tracks.size(); ++i) {
            if (visibleAt(plan.tracks[i].mask, 0)) continue;
            auto const position = triggerPosition();
            appendAlpha(payload, 15.f, position.y, stateGroups[i], false, 0);
        }
        for (std::size_t i = 0; i < plan.motionTracks.size(); ++i) {
            if (visibleAt(plan.motionTracks[i].mask, 0)) continue;
            auto const position = triggerPosition();
            appendAlpha(payload, 15.f, position.y, motionGroups[i], false, 0);
        }

        auto eventGroupForFrame = [&](std::size_t frame) {
            return options.loop ? eventGroups[frame] : eventGroups[frame - 1];
        };

        // Precompute end-of-cycle offsets for snap motion tracks so loop wrap at frame 0
        // matches motionMoveCount() 1-to-1.
        std::vector<std::pair<float, float>> snapCur(plan.motionTracks.size(), {0.f, 0.f});
        std::vector<std::pair<float, float>> snapEnd(plan.motionTracks.size(), {0.f, 0.f});
        constexpr float kMoveEps = 1e-3f;
        for (std::size_t i = 0; i < plan.motionTracks.size(); ++i) {
            auto const& track = plan.motionTracks[i];
            if (!track.snap) continue;
            float cx = 0.f;
            float cy = 0.f;
            for (std::size_t f = 1; f < plan.frames.size(); ++f) {
                auto const* k = keyAt(track, static_cast<int>(f));
                if (!k) continue;
                if (std::abs(k->x - cx) > kMoveEps || std::abs(k->y - cy) > kMoveEps) {
                    cx = k->x;
                    cy = k->y;
                }
            }
            snapEnd[i] = {cx, cy};
        }

        // move towards the next pose during the current frame so the pose lands at the next frame boundary.
        auto appendMotionStep = [&](std::size_t frame, std::size_t next, int eventGroup) {
            for (std::size_t i = 0; i < plan.motionTracks.size(); ++i) {
                auto const& track = plan.motionTracks[i];
                if (track.snap) continue;
                auto const* from = keyAt(track, static_cast<int>(frame));
                auto const* to = keyAt(track, static_cast<int>(next));
                float stepX = 0.f;
                float stepY = 0.f;
                if (from && to) {
                    stepX = to->x - from->x;
                    stepY = to->y - from->y;
                } else if (from && options.loop) {
                    stepX = -from->x;
                    stepY = -from->y;
                } else {
                    continue;
                }
                if (std::abs(stepX) <= kMoveEps && std::abs(stepY) <= kMoveEps) continue;
                auto const position = triggerPosition();
                float const duration = to && (std::abs(stepX) + std::abs(stepY) <= 4.001f)
                    ? std::max(plan.frames[frame].delayMs, 10) / 1000.f
                    : 0.f;
                appendMove(
                    payload, position.x, position.y, motionGroups[i],
                    stepX * options.pixelSize / moveScale,
                    -stepY * options.pixelSize / moveScale,
                    duration, eventGroup);
            }
        };

        appendSpawn(
            payload, startX, triggerY, eventGroupForFrame(1),
            std::max(plan.frames.front().delayMs, 10) / 1000.f, 0);
        // without loop frame zero has no event group of its own: its motion
        // goes loose and starts with the level, like the initial offs.
        if (!options.loop) appendMotionStep(0, 1, 0);
        std::size_t const firstTransition = options.loop ? 0 : 1;
        for (std::size_t frame = firstTransition; frame < plan.frames.size(); ++frame) {
            int const eventGroup = eventGroupForFrame(frame);
            std::size_t const previous = frame == 0 ? plan.frames.size() - 1 : frame - 1;
            for (std::size_t track = 0; track < plan.tracks.size(); ++track) {
                bool const changed =
                    visibleAt(plan.tracks[track].mask, static_cast<int>(frame)) !=
                    visibleAt(plan.tracks[track].mask, static_cast<int>(previous));
                if (!changed) continue;
                auto const position = triggerPosition();
                appendAlpha(
                    payload, position.x, position.y, stateGroups[track],
                    visibleAt(plan.tracks[track].mask, static_cast<int>(frame)), eventGroup);
            }
            for (std::size_t track = 0; track < plan.motionTracks.size(); ++track) {
                bool const changed =
                    visibleAt(plan.motionTracks[track].mask, static_cast<int>(frame)) !=
                    visibleAt(plan.motionTracks[track].mask, static_cast<int>(previous));
                if (!changed) continue;
                auto const position = triggerPosition();
                appendAlpha(
                    payload, position.x, position.y, motionGroups[track],
                    visibleAt(plan.motionTracks[track].mask, static_cast<int>(frame)),
                    eventGroup);
            }
            // Instant frame-boundary moves for snap motion tracks.
            for (std::size_t i = 0; i < plan.motionTracks.size(); ++i) {
                auto const& track = plan.motionTracks[i];
                if (!track.snap) continue;
                if (frame == 0) {
                    auto const* k0 = keyAt(track, 0);
                    float const targetX = k0 ? k0->x : 0.f;
                    float const targetY = k0 ? k0->y : 0.f;
                    float const dx = targetX - snapEnd[i].first;
                    float const dy = targetY - snapEnd[i].second;
                    if (std::abs(dx) > kMoveEps || std::abs(dy) > kMoveEps) {
                        auto const position = triggerPosition();
                        appendMove(
                            payload, position.x, position.y, motionGroups[i],
                            dx * options.pixelSize / moveScale,
                            -dy * options.pixelSize / moveScale,
                            0.f, eventGroup);
                    }
                } else {
                    auto const* k = keyAt(track, static_cast<int>(frame));
                    if (!k) continue;
                    float const dx = k->x - snapCur[i].first;
                    float const dy = k->y - snapCur[i].second;
                    if (std::abs(dx) > kMoveEps || std::abs(dy) > kMoveEps) {
                        auto const position = triggerPosition();
                        appendMove(
                            payload, position.x, position.y, motionGroups[i],
                            dx * options.pixelSize / moveScale,
                            -dy * options.pixelSize / moveScale,
                            0.f, eventGroup);
                        snapCur[i] = {k->x, k->y};
                    }
                }
            }

            bool const hasNext = frame + 1 < plan.frames.size();
            if (hasNext || options.loop) {
                std::size_t const next = hasNext ? frame + 1 : 0;
                appendMotionStep(frame, next, eventGroup);
                auto const position = triggerPosition();
                appendSpawn(
                    payload, position.x, position.y, eventGroupForFrame(next),
                    std::max(plan.frames[frame].delayMs, 10) / 1000.f, eventGroup);
            }
        }
    }

    if (static_cast<std::size_t>(std::count(payload.begin(), payload.end(), ';')) !=
        plan.totalObjects) {
        return Err(tx("El plan genero una cantidad de objetos inconsistente.", "The plan generated an inconsistent object count."));
    }
    return Ok(PreparedImport{
        std::move(payload), std::move(channels), std::move(groups), plan.totalObjects});
}

Result<> installPalette(
    GJEffectManager* effects,
    ImportPlan const& plan,
    std::vector<int> const& channels
) {
    bool const hasExplicitOpacities = plan.paletteOpacities.size() == plan.palette.size();
    for (std::size_t i = 0; i < plan.palette.size(); ++i) {
        auto const& color = plan.palette[i];
        bool const glow = !hasExplicitOpacities &&
            i >= plan.glowPaletteStart &&
            static_cast<int>(i) != plan.softBackdropColor;
        float const opacityScale = i < plan.glowOpacityScales.size()
            ? plan.glowOpacityScales[i] : 1.f;
        float const opacity = hasExplicitOpacities
            ? std::clamp(plan.paletteOpacities[i], 0.f, 1.f)
            : (glow ? std::clamp(plan.glowOpacity * opacityScale, 0.f, 1.f) : 1.f);
        ccColor3B const gdColor{color.r, color.g, color.b};
        auto* action = ColorAction::create(
            gdColor, gdColor, 0.f, 0.0, glow, 0, opacity, opacity);
        if (!action) {
            removeColors(effects, std::vector<int>(
                channels.begin(), channels.begin() + static_cast<std::ptrdiff_t>(i)));
            return Err(tx("No se pudo crear la paleta del GIF.", "Could not create the GIF palette."));
        }
        action->m_colorID = channels[i];
        action->m_color = gdColor;
        action->m_fromColor = gdColor;
        action->m_toColor = gdColor;
        action->m_blending = glow;
        action->m_currentOpacity = opacity;
        action->m_fromOpacity = opacity;
        action->m_toOpacity = opacity;
        effects->setColorAction(action, channels[i]);
        effects->updateColorAction(action);
    }
    return Ok();
}

void removeCreated(LevelEditorLayer* editor, CCArray* created) {
    if (!created) return;
    for (auto* item : CCArrayExt<CCObject*>(created)) {
        if (auto* object = typeinfo_cast<GameObject*>(item)) {
            editor->removeObject(object, true);
        }
    }
}

char const* stageText(BuildStage stage) {
    switch (stage) {
        case BuildStage::Preparing: return tx("Preparando", "Preparing");
        case BuildStage::Resizing: return tx("Revisando imagen", "Checking image");
        case BuildStage::Palette: return tx("Ajustando colores", "Adjusting colors");
        case BuildStage::Geometry: return tx("Trazando curvas", "Tracing curves");
        case BuildStage::Reviewing: return tx("Comparando resultado", "Comparing result");
        case BuildStage::Refining: return tx("Refinando", "Refining");
        case BuildStage::Done: return tx("Listo", "Done");
    }
    return tx("Procesando", "Processing");
}

class BackgroundImportJob : public CCNode {
public:
    static BackgroundImportJob* create(
        EditorUI* ui,
        std::shared_ptr<SourceAnimation> source,
        Options const& options,
        CCPoint center
    ) {
        auto* ret = new BackgroundImportJob();
        if (ret && ret->initialize(ui, std::move(source), options, center)) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

private:
    enum class Phase {
        Analyzing,
        Emitting,
    };

    bool initialize(
        EditorUI* ui,
        std::shared_ptr<SourceAnimation> source,
        Options const& options,
        CCPoint center
    ) {
        if (!CCNode::init()) return false;
        m_ui = ui;
        m_source = std::move(source);
        m_options = options;
        m_center = center;
        m_progress = std::make_shared<AsyncProgress>();
        setID("gif-import-background-job"_spr);
        setContentSize({230.f, 36.f});

        auto* panel = paimon::SpriteHelper::createDarkPanel(230.f, 36.f, 220, 5.f);
        panel->setAnchorPoint({0.f, 0.f});
        addChild(panel);

        m_label = CCLabelBMFont::create(tx("Preparando dibujo...", "Preparing drawing..."), "bigFont.fnt");
        m_label->setScale(0.34f);
        m_label->setPosition({115.f, 22.f});
        addChild(m_label, 2);

        auto* track = CCLayerColor::create({0, 0, 0, 150}, 210.f, 4.f);
        track->ignoreAnchorPointForPosition(false);
        track->setAnchorPoint({0.f, 0.f});
        track->setPosition({10.f, 6.f});
        addChild(track, 1);

        m_fill = CCLayerColor::create({90, 225, 150, 255}, 210.f, 4.f);
        m_fill->ignoreAnchorPointForPosition(false);
        m_fill->setAnchorPoint({0.f, 0.f});
        m_fill->setPosition({10.f, 6.f});
        m_fill->setScaleX(0.f);
        addChild(m_fill, 2);

        auto const win = CCDirector::get()->getWinSize();
        setPosition({win.width * 0.5f - 115.f, win.height - 43.f});
        if (!startBuild()) return false;
        schedule(schedule_selector(BackgroundImportJob::tick));
        return true;
    }

    bool startBuild() {
        auto source = m_source;
        auto const options = m_options;
        auto progress = m_progress;
        return paimon::ThreadTracker::get().spawn([source, options, progress] {
            geode::utils::thread::setName("Paimon GIF Background Plan");
            BuildResult result;
            try {
            if (source->isSvg()) {
                progress->stage.store(static_cast<int>(BuildStage::Geometry), std::memory_order_relaxed);
                progress->value.store(0.25f, std::memory_order_relaxed);
                auto svgRes = buildSvgPlan(source->svgContent, svgOptionsFromImportOptions(options));
                progress->stage.store(static_cast<int>(BuildStage::Done), std::memory_order_relaxed);
                progress->value.store(1.f, std::memory_order_relaxed);
                result.plan = std::move(svgRes.plan);
                result.error = std::move(svgRes.error);
            } else if (source->hasSvgFrames()) {
                progress->stage.store(static_cast<int>(BuildStage::Geometry), std::memory_order_relaxed);
                progress->value.store(0.20f, std::memory_order_relaxed);
                auto svgRes = buildAnimatedSvgPlan(
                    source->svgFrames,
                    svgOptionsFromImportOptions(options),
                    options.loop,
                    source->sourceFrameCount,
                    [progress](int done, int total) {
                        if (total > 0) {
                            float const frac = static_cast<float>(done) / static_cast<float>(total);
                            progress->value.store(0.20f + frac * 0.78f, std::memory_order_relaxed);
                        }
                    },
                    nullptr,
                    options.motion);
                progress->stage.store(static_cast<int>(BuildStage::Done), std::memory_order_relaxed);
                progress->value.store(1.f, std::memory_order_relaxed);
                result.plan = std::move(svgRes.plan);
                result.error = std::move(svgRes.error);
            } else if (modeUsesSvgConversion(options.mode) && OpenVectorBootstrap::get().exists()) {
                int const expectedFrames = std::clamp(
                    options.maxFrames, 1, std::max(1, static_cast<int>(source->frames.size())));
                progress->vectorizing.store(true, std::memory_order_relaxed);
                progress->vecDone.store(0, std::memory_order_relaxed);
                progress->vecTotal.store(expectedFrames, std::memory_order_relaxed);
                progress->stage.store(static_cast<int>(BuildStage::Preparing), std::memory_order_relaxed);
                progress->value.store(0.05f, std::memory_order_relaxed);
                auto const quality = static_cast<OpenVectorQuality>(
                    std::clamp(options.svgQuality, 0, 2));
                auto vecRes = OpenVectorRunner::vectorizeFramesToSvg(
                    *source,
                    options.maxFrames,
                    quality,
                    [progress](int done, int total) {
                        progress->vecDone.store(done, std::memory_order_relaxed);
                        progress->vecTotal.store(total, std::memory_order_relaxed);
                        if (total > 0) {
                            float const frac = static_cast<float>(done) / static_cast<float>(total);
                            progress->value.store(0.05f + frac * 0.65f, std::memory_order_relaxed);
                        }
                    });
                progress->vectorizing.store(false, std::memory_order_relaxed);
                if (!vecRes) {
                    result.error = std::move(vecRes.error);
                } else {
                    progress->stage.store(static_cast<int>(BuildStage::Geometry), std::memory_order_relaxed);
                    progress->value.store(0.72f, std::memory_order_relaxed);
                    auto svgRes = buildAnimatedSvgPlan(
                        vecRes.frames,
                        svgOptionsFromImportOptions(options),
                        options.loop,
                        vecRes.sourceFrames,
                        [progress](int done, int total) {
                            if (total > 0) {
                                float const frac = static_cast<float>(done) / static_cast<float>(total);
                                progress->value.store(0.72f + frac * 0.26f, std::memory_order_relaxed);
                            }
                        },
                        nullptr,
                        options.motion);
                    progress->stage.store(static_cast<int>(BuildStage::Done), std::memory_order_relaxed);
                    progress->value.store(1.f, std::memory_order_relaxed);
                    result.plan = std::move(svgRes.plan);
                    result.error = std::move(svgRes.error);
                }
            } else {
                result = buildPlan(
                    *source, options, [progress](BuildProgress const& update) {
                        progress->value.store(update.value, std::memory_order_relaxed);
                        progress->stage.store(
                            static_cast<int>(update.stage), std::memory_order_relaxed);
                        progress->pass.store(update.pass, std::memory_order_relaxed);
                        progress->passes.store(update.passes, std::memory_order_relaxed);
                    });
            }
            } catch (std::exception const& error) {
                result = BuildResult{};
                result.error = error.what();
            } catch (...) {
                result = BuildResult{};
                result.error = tx("Error inesperado al preparar el GIF.", "Unexpected error while preparing the GIF.");
            }
            std::lock_guard lock(progress->mutex);
            progress->result = std::move(result);
        });
    }

    void beginEmission(BuildResult result) {
        if (!result) {
            fail(result.error);
            return;
        }
        auto ui = m_ui.lock();
        auto* editor = LevelEditorLayer::get();
        if (!ui || !editor || ui->m_editorLayer != editor) {
            fail(tx("El editor ya no esta disponible.", "The editor is no longer available."));
            return;
        }

        float const margin = m_options.pixelSize;
        CCPoint const origin{
            m_center.x - (result.plan.width * m_options.pixelSize + margin) * 0.5f,
            m_center.y - (result.plan.height * m_options.pixelSize + margin) * 0.5f
        };
        auto preparedResult = prepareImport(ui.data(), result.plan, m_options, origin);
        if (preparedResult.isErr()) {
            fail(preparedResult.unwrapErr());
            return;
        }

        auto* settings = editor->m_levelSettings;
        auto* effects = settings ? settings->m_effectManager : nullptr;
        auto prepared = std::move(preparedResult.unwrap());
        auto paletteResult = installPalette(effects, result.plan, prepared.channels);
        if (paletteResult.isErr()) {
            fail(paletteResult.unwrapErr());
            return;
        }
        editor->m_updateColorSprites = true;
        editor->updateLevelColors();

        m_total = prepared.objects;
        m_created.reserve(m_total);
        m_prepared = std::move(prepared);
        m_source.reset();
        m_phase = Phase::Emitting;
        auto& collab = paimon::collab::CollabManager::get();
        if (collab.connected()) collab.sendLevelSettings(false);
    }

    void tick(float) {
        bool const needsRenderModule = m_options.mode == ImportMode::Render;
        if (!paimon::modules::isEnabled("paimbnails.gifimport.editor") ||
            (needsRenderModule && !paimon::modules::isEnabled("paimbnails.gifrender.editor"))) {
            fail(tx("La construccion en segundo plano fue desactivada.", "Background building was disabled."),
                 m_phase == Phase::Emitting);
            return;
        }
        if (m_phase == Phase::Analyzing) {
            std::optional<BuildResult> result;
            {
                std::lock_guard lock(m_progress->mutex);
                if (m_progress->result) result = std::move(m_progress->result);
            }
            if (result) {
                beginEmission(std::move(*result));
                return;
            }
            float const value = m_progress->value.load(std::memory_order_relaxed);
            m_fill->setScaleX(value * 0.7f);
            if (m_progress->vectorizing.load(std::memory_order_relaxed)) {
                int const done = m_progress->vecDone.load(std::memory_order_relaxed);
                int const total = m_progress->vecTotal.load(std::memory_order_relaxed);
                std::string text = total > 1
                    ? fmt::format(fmt::runtime(tx("Vectorizando {}/{} | {:.0f}%", "Vectorizing {}/{} | {:.0f}%")), done, total, value * 100.f)
                    : fmt::format(fmt::runtime(tx("Vectorizando SVG | {:.0f}%", "Vectorizing SVG | {:.0f}%")), value * 100.f);
                m_label->setString(text.c_str());
                return;
            }
            auto const stage = static_cast<BuildStage>(
                m_progress->stage.load(std::memory_order_relaxed));
            int const pass = m_progress->pass.load(std::memory_order_relaxed);
            int const passes = m_progress->passes.load(std::memory_order_relaxed);
            std::string text = passes > 1
                ? fmt::format("Render {}/{} | {} | {:.0f}%", pass, passes,
                              stageText(stage), value * 100.f)
                : fmt::format("{} | {:.0f}%", stageText(stage), value * 100.f);
            m_label->setString(text.c_str());
            return;
        }
        emitBatch();
    }

    void emitBatch() {
        if (!m_prepared) return;
        auto ui = m_ui.lock();
        auto* editor = LevelEditorLayer::get();
        if (!ui || !editor || ui->m_editorLayer != editor) {
            fail(tx("El editor ya no esta disponible.", "The editor is no longer available."), true);
            return;
        }

        constexpr std::size_t kBatchSize = 16;
        auto const& payload = m_prepared->payload;
        std::size_t end = m_cursor;
        std::size_t count = 0;
        while (count < kBatchSize && end < payload.size()) {
            auto const separator = payload.find(';', end);
            if (separator == std::string::npos) break;
            end = separator + 1;
            ++count;
        }
        if (count == 0) {
            fail(tx("El dibujo incremental quedo incompleto.", "Incremental drawing was incomplete."), true);
            return;
        }

        auto const batch = payload.substr(m_cursor, end - m_cursor);
        CCArray* created = editor->createObjectsFromString(batch, false, true);
        if (!created || created->count() != count) {
            removeCreated(editor, created);
            fail(tx("GD no pudo crear un lote del dibujo.", "GD could not create a drawing batch."), true);
            return;
        }

        editor->updateObjectColors(created);
        for (auto* item : CCArrayExt<CCObject*>(created)) {
            if (auto* object = typeinfo_cast<GameObject*>(item)) {
                m_created.emplace_back(object);
            }
        }
        auto& collab = paimon::collab::CollabManager::get();
        if (collab.connected()) collab.sendCreatedObjects(created);

        m_cursor = end;
        m_createdCount += count;
        float const progress = m_total > 0
            ? static_cast<float>(m_createdCount) / m_total : 1.f;
        m_fill->setScaleX(0.7f + progress * 0.3f);
        m_label->setString(fmt::format(
            fmt::runtime(tx("Construyendo | {} / {} objetos", "Building | {} / {} objects")), m_createdCount, m_total).c_str());
        if (m_cursor < payload.size()) return;

        editor->dirtifyTriggers();
        editor->updateGradientLayers();
        if (collab.connected()) {
            auto created = CCArray::create();
            for (auto const& weak : m_created) {
                if (auto obj = weak.lock()) created->addObject(obj.data());
            }
            collab.sendCreatedObjects(created);
            collab.sendLevelSettings(false);
        }
        PaimonNotify::show(
            fmt::format(fmt::runtime(tx("Dibujo terminado: {} objetos", "Drawing finished: {} objects")), m_createdCount),
            NotificationIcon::Success);
        removeFromParent();
    }

    void fail(std::string const& message, bool rollback = false) {
        if (rollback) {
            auto ui = m_ui.lock();
            if (ui && ui->m_editorLayer) {
                auto* editor = ui->m_editorLayer;
                for (auto const& weak : m_created) {
                    if (auto object = weak.lock()) editor->removeObject(object.data(), true);
                }
                auto* settings = editor->m_levelSettings;
                auto* effects = settings ? settings->m_effectManager : nullptr;
                if (effects && m_prepared) removeColors(effects, m_prepared->channels);
                auto& collab = paimon::collab::CollabManager::get();
                if (collab.connected()) collab.sendLevelSettings(false);
            }
        }
        PaimonNotify::show(message, NotificationIcon::Error);
        removeFromParent();
    }

    Phase m_phase = Phase::Analyzing;
    WeakRef<EditorUI> m_ui;
    std::shared_ptr<SourceAnimation> m_source;
    Options m_options;
    CCPoint m_center;
    std::shared_ptr<AsyncProgress> m_progress;
    std::optional<PreparedImport> m_prepared;
    std::vector<WeakRef<GameObject>> m_created;
    std::size_t m_cursor = 0;
    std::size_t m_createdCount = 0;
    std::size_t m_total = 0;
    Ref<CCLabelBMFont> m_label;
    Ref<CCLayerColor> m_fill;
};

} // namespace

Result<EmitReport> emitToEditor(
    EditorUI* ui,
    ImportPlan const& plan,
    Options const& options,
    CCPoint origin
) {
    auto preparedResult = prepareImport(ui, plan, options, origin);
    if (preparedResult.isErr()) return Err(preparedResult.unwrapErr());
    auto prepared = std::move(preparedResult.unwrap());
    auto* editor = ui->m_editorLayer;
    auto* settings = editor->m_levelSettings;
    auto* effects = settings ? settings->m_effectManager : nullptr;
    auto paletteResult = installPalette(effects, plan, prepared.channels);
    if (paletteResult.isErr()) return Err(paletteResult.unwrapErr());
    editor->m_updateColorSprites = true;
    editor->updateLevelColors();

    CCArray* created = editor->createObjectsFromString(prepared.payload, false, true);
    if (!created || created->count() != plan.totalObjects) {
        removeCreated(editor, created);
        removeColors(effects, prepared.channels);
        return Err(tx("GD no pudo crear todos los objetos; no se aplico la importacion.", "GD could not create all objects; import was not applied."));
    }

    editor->updateObjectColors(created);
    editor->dirtifyTriggers();
    editor->updateGradientLayers();
    ui->deselectAll();
    ui->selectObjects(created, false);

    auto& collab = paimon::collab::CollabManager::get();
    if (collab.connected()) {
        collab.sendCreatedObjects(created);
        collab.sendLevelSettings(false);
    }

    return Ok(EmitReport{
        plan.totalObjects,
        static_cast<int>(prepared.channels.size()),
        static_cast<int>(prepared.groups.size())
    });
}

Result<> startBackgroundImport(
    EditorUI* ui,
    std::shared_ptr<SourceAnimation> source,
    Options const& options,
    CCPoint center
) {
    if (options.mode == ImportMode::Render &&
        !paimon::modules::isEnabled("paimbnails.gifrender.editor")) {
        return Err(tx("El submodulo Render esta desactivado.", "The Render submodule is disabled."));
    }
    if (!ui || !ui->m_editorLayer || !source) {
        return Err(tx("El editor o la imagen ya no estan disponibles.", "The editor or image is no longer available."));
    }
    if (ui->getChildByID("gif-import-background-job"_spr)) {
        return Err(tx("Ya hay un dibujo construyendose en segundo plano.", "A drawing is already being built in the background."));
    }

    auto* job = BackgroundImportJob::create(ui, std::move(source), options, center);
    if (!job) return Err(tx("No se pudo iniciar la construccion en segundo plano.", "Could not start background building."));
    ui->addChild(job, 9999);
    return Ok();
}

} // namespace paimon::gifimport
