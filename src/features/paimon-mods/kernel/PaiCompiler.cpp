#include "PaiCompiler.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <unordered_map>

namespace paimon::mods {

namespace {

class CompilerState {
public:
    explicit CompilerState(PmodDocument const& doc) : m_doc(doc) {}

    CompileResult run() {
        CompileResult out;
        std::string limitErr;
        if (!validateAstLimits(m_doc, &limitErr)) {
            out.error = limitErr;
            return out;
        }

        m_prog.manifest = m_doc.manifest;
        m_prog.settings = m_doc.settings;
        m_prog.astFingerprint = computeAstFingerprint(m_doc);

        for (auto const& hat : m_doc.scripts) {
            auto const* def = findBlockDef(hat.kind);
            if (!def || def->shape != BlockShape::Hat) {
                out.error = "Invalid top-level event block: " + hat.kind;
                out.errorBlockId = hat.id;
                return out;
            }
            m_prog.capabilities |= def->capabilities;
            m_prog.subscribedEvents |= def->eventBit;

            CompiledHandler handler;
            handler.eventBit = def->eventBit;
            handler.eventKind = hat.kind;
            handler.hatBlockId = hat.id;
            handler.entryPc = static_cast<uint32_t>(m_prog.code.size());

            if (auto pname = hatTextFilterParam(hat.kind); !pname.empty()) {
                if (auto it = hat.inputs.find(std::string(pname)); it != hat.inputs.end() && !it->second.isBlock) {
                    handler.filterText = it->second.literal;
                }
                std::string lowered;
                for (unsigned char c : handler.filterText) lowered.push_back(static_cast<char>(std::tolower(c)));
                if (lowered == "any" || lowered == "*" || lowered == "all") handler.filterText.clear();
            }
            if (auto pname = hatNumberFilterParam(hat.kind); !pname.empty()) {
                double fallback = hat.kind == "event.percent_reached" ? 50.0 : (hat.kind == "event.timeout" ? 2.0 : 1.0);
                double v = fallback;
                if (auto it = hat.inputs.find(std::string(pname)); it != hat.inputs.end() && !it->second.isBlock) {
                    char* endPtr = nullptr;
                    double d = std::strtod(it->second.literal.c_str(), &endPtr);
                    if (endPtr && endPtr != it->second.literal.c_str() && std::isfinite(d)) v = d;
                }
                if (hat.kind == "event.interval") v = std::clamp(v, 0.1, 300.0);
                else if (hat.kind == "event.timeout") v = std::clamp(v, 0.0, 3600.0);
                else v = std::clamp(v, 0.0, 100.0);
                handler.filterNumber = v;
            }

            uint16_t hatSrc = registerSourceBlock(hat.id);
            if (!compileBody(hat.body, out)) return out;
            emit(OpCode::Halt, 0, hatSrc);
            m_prog.handlers.push_back(std::move(handler));
        }

        m_prog.requiresSafeMode = capabilitiesRequireSafeMode(m_prog.capabilities);
        m_prog.isFairPlay = !m_prog.requiresSafeMode;

        out.ok = true;
        out.program = std::move(m_prog);
        return out;
    }

private:
    PmodDocument const& m_doc;
    PaiProgram m_prog;
    std::unordered_map<std::string, int32_t> m_strIndex;
    std::unordered_map<std::string, uint16_t> m_srcIndex;

    int32_t internNum(double v) {
        if (!std::isfinite(v)) v = 0.0;
        m_prog.numPool.push_back(v);
        return static_cast<int32_t>(m_prog.numPool.size() - 1);
    }

    int32_t internStr(std::string const& s) {
        if (auto it = m_strIndex.find(s); it != m_strIndex.end()) return it->second;
        int32_t idx = static_cast<int32_t>(m_prog.strPool.size());
        m_prog.strPool.push_back(s);
        m_strIndex[s] = idx;
        return idx;
    }

    uint16_t registerSourceBlock(std::string const& id) {
        if (auto it = m_srcIndex.find(id); it != m_srcIndex.end()) return it->second;
        uint16_t idx = static_cast<uint16_t>(m_prog.sourceBlockIds.size());
        m_prog.sourceBlockIds.push_back(id);
        m_srcIndex[id] = idx;
        return idx;
    }

    size_t emit(OpCode op, int32_t operand, uint16_t srcIdx) {
        size_t pc = m_prog.code.size();
        m_prog.code.push_back(Instruction{op, operand, srcIdx});
        return pc;
    }

    ExprNode inputOrDefault(BlockNode const& b, BlockDef const& def, std::string const& name) const {
        if (auto it = b.inputs.find(name); it != b.inputs.end()) return it->second;
        for (auto const& p : def.params) {
            if (p.name == name) return ExprNode::makeLiteral(p.defaultValue, p.kind);
        }
        return ExprNode::makeLiteral("", ValueKind::Text);
    }

    bool compileExpr(ExprNode const& e, uint16_t srcIdx, CompileResult& errOut) {
        if (!e.isBlock) {
            if (e.literalKind == ValueKind::Bool) {
                bool bv = (e.literal == "true" || e.literal == "1");
                emit(OpCode::PushBool, bv ? 1 : 0, srcIdx);
                return true;
            }
            if (e.literalKind == ValueKind::Number) {
                double dv = std::strtod(e.literal.c_str(), nullptr);
                emit(OpCode::PushNum, internNum(dv), srcIdx);
                return true;
            }
            emit(OpCode::PushStr, internStr(e.literal), srcIdx);
            return true;
        }

        auto const* def = findBlockDef(e.blockKind);
        if (!def) {
            errOut.error = "Unknown expression block: " + e.blockKind;
            return false;
        }
        m_prog.capabilities |= def->capabilities;

        auto argOr = [&](std::string const& name, std::string const& fb, ValueKind kind) -> ExprNode {
            if (auto it = e.args.find(name); it != e.args.end()) return it->second;
            return ExprNode::makeLiteral(fb, kind);
        };

        auto const& k = e.blockKind;
        if (k == "sensor.percent")        { emit(OpCode::SensorPercent, 0, srcIdx); return true; }
        if (k == "sensor.best_percent")   { emit(OpCode::SensorBestPercent, 0, srcIdx); return true; }
        if (k == "sensor.is_new_best")    { emit(OpCode::SensorIsNewBest, 0, srcIdx); return true; }
        if (k == "sensor.attempts")       { emit(OpCode::SensorAttempts, 0, srcIdx); return true; }
        if (k == "sensor.deaths_session") { emit(OpCode::SensorDeathsSession, 0, srcIdx); return true; }
        if (k == "sensor.is_practice")    { emit(OpCode::SensorIsPractice, 0, srcIdx); return true; }
        if (k == "sensor.gamemode")       { emit(OpCode::SensorGamemode, 0, srcIdx); return true; }
        if (k == "sensor.is_mini")        { emit(OpCode::SensorIsMini, 0, srcIdx); return true; }
        if (k == "sensor.is_dual")        { emit(OpCode::SensorIsDual, 0, srcIdx); return true; }
        if (k == "sensor.is_upside_down") { emit(OpCode::SensorIsUpsideDown, 0, srcIdx); return true; }
        if (k == "sensor.level_name")     { emit(OpCode::SensorLevelName, 0, srcIdx); return true; }
        if (k == "sensor.level_id")       { emit(OpCode::SensorLevelId, 0, srcIdx); return true; }
        if (k == "sensor.level_stars")    { emit(OpCode::SensorLevelStars, 0, srcIdx); return true; }
        if (k == "sensor.is_demon")       { emit(OpCode::SensorIsDemon, 0, srcIdx); return true; }
        if (k == "sensor.is_platformer")  { emit(OpCode::SensorIsPlatformer, 0, srcIdx); return true; }
        if (k == "sensor.player_x")       { emit(OpCode::SensorPlayerX, 0, srcIdx); return true; }
        if (k == "sensor.player_y")       { emit(OpCode::SensorPlayerY, 0, srcIdx); return true; }
        if (k == "sensor.player_vel_y")   { emit(OpCode::SensorPlayerVelY, 0, srcIdx); return true; }
        if (k == "sensor.mouse_x")        { emit(OpCode::SensorMouseX, 0, srcIdx); return true; }
        if (k == "sensor.mouse_y")        { emit(OpCode::SensorMouseY, 0, srcIdx); return true; }
        if (k == "sensor.win_width")      { emit(OpCode::SensorWinWidth, 0, srcIdx); return true; }
        if (k == "sensor.win_height")     { emit(OpCode::SensorWinHeight, 0, srcIdx); return true; }
        if (k == "sensor.fps")            { emit(OpCode::SensorFps, 0, srcIdx); return true; }
        if (k == "sensor.time")           { emit(OpCode::SensorTime, 0, srcIdx); return true; }
        if (k == "sensor.screen")         { emit(OpCode::SensorScreen, 0, srcIdx); return true; }
        if (k == "sensor.beat_energy")    { emit(OpCode::SensorBeatEnergy, 0, srcIdx); return true; }
        if (k == "sensor.username")       { emit(OpCode::SensorUsername, 0, srcIdx); return true; }
        if (k == "sensor.is_editor")      { emit(OpCode::SensorIsEditor, 0, srcIdx); return true; }
        if (k == "sensor.total_mods_active") { emit(OpCode::SensorTotalModsActive, 0, srcIdx); return true; }

        if (k == "sensor.node_exists") {
            if (!compileExpr(argOr("node_id", "main-title", ValueKind::Text), srcIdx, errOut)) return false;
            emit(OpCode::SensorNodeExists, 0, srcIdx);
            return true;
        }
        if (k == "sensor.asset_x" || k == "sensor.asset_y") {
            if (!compileExpr(argOr("id", "asset_1", ValueKind::Text), srcIdx, errOut)) return false;
            emit(k == "sensor.asset_x" ? OpCode::SensorAssetX : OpCode::SensorAssetY, 0, srcIdx);
            return true;
        }

        if (k == "data.get_var") {
            auto name = argOr("name", "var", ValueKind::Text);
            emit(OpCode::LoadVar, internStr(name.literal), srcIdx);
            return true;
        }
        if (k == "data.list_get") {
            if (!compileExpr(argOr("list", "items", ValueKind::Text), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("index", "0", ValueKind::Number), srcIdx, errOut)) return false;
            emit(OpCode::ListGet, 0, srcIdx);
            return true;
        }
        if (k == "data.list_len") {
            if (!compileExpr(argOr("list", "items", ValueKind::Text), srcIdx, errOut)) return false;
            emit(OpCode::ListLen, 0, srcIdx);
            return true;
        }
        if (k == "data.get_setting") {
            auto key = argOr("key", "", ValueKind::Text);
            emit(OpCode::LoadSetting, internStr(key.literal), srcIdx);
            return true;
        }
        if (k == "data.load_persist") {
            if (!compileExpr(argOr("key", "k", ValueKind::Text), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("fallback", "0", ValueKind::Number), srcIdx, errOut)) return false;
            emit(OpCode::LoadPersist, 0, srcIdx);
            return true;
        }
        if (k == "logic.not") {
            if (!compileExpr(argOr("a", "false", ValueKind::Bool), srcIdx, errOut)) return false;
            emit(OpCode::LogicNot, 0, srcIdx);
            return true;
        }
        if (k == "logic.and" || k == "logic.or") {
            if (!compileExpr(argOr("a", "true", ValueKind::Bool), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("b", "true", ValueKind::Bool), srcIdx, errOut)) return false;
            emit(k == "logic.and" ? OpCode::LogicAnd : OpCode::LogicOr, 0, srcIdx);
            return true;
        }
        if (k == "logic.compare") {
            if (!compileExpr(argOr("a", "0", ValueKind::Number), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("b", "0", ValueKind::Number), srcIdx, errOut)) return false;
            auto opStr = argOr("op", "==", ValueKind::Choice).literal;
            OpCode op = OpCode::CmpEq;
            if (opStr == "!=") op = OpCode::CmpNeq;
            else if (opStr == ">") op = OpCode::CmpGt;
            else if (opStr == ">=") op = OpCode::CmpGe;
            else if (opStr == "<") op = OpCode::CmpLt;
            else if (opStr == "<=") op = OpCode::CmpLe;
            emit(op, 0, srcIdx);
            return true;
        }
        if (k == "math.op") {
            if (!compileExpr(argOr("a", "0", ValueKind::Number), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("b", "0", ValueKind::Number), srcIdx, errOut)) return false;
            auto opStr = argOr("op", "+", ValueKind::Choice).literal;
            OpCode op = OpCode::Add;
            if (opStr == "-") op = OpCode::Sub;
            else if (opStr == "*") op = OpCode::Mul;
            else if (opStr == "/") op = OpCode::Div;
            else if (opStr == "%") op = OpCode::Mod;
            else if (opStr == "min") op = OpCode::MathMin;
            else if (opStr == "max") op = OpCode::MathMax;
            else if (opStr == "pow") op = OpCode::MathPow;
            emit(op, 0, srcIdx);
            return true;
        }
        if (k == "math.unary") {
            if (!compileExpr(argOr("x", "0", ValueKind::Number), srcIdx, errOut)) return false;
            auto fn = argOr("fn", "round", ValueKind::Choice).literal;
            OpCode op = OpCode::MathRound;
            if (fn == "sin") op = OpCode::MathSin;
            else if (fn == "cos") op = OpCode::MathCos;
            else if (fn == "abs") op = OpCode::MathAbs;
            else if (fn == "floor") op = OpCode::MathFloor;
            else if (fn == "sqrt") op = OpCode::MathSqrt;
            emit(op, 0, srcIdx);
            return true;
        }
        if (k == "math.lerp") {
            if (!compileExpr(argOr("a", "0", ValueKind::Number), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("b", "100", ValueKind::Number), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("t", "0.5", ValueKind::Number), srcIdx, errOut)) return false;
            emit(OpCode::MathLerp, 0, srcIdx);
            return true;
        }
        if (k == "math.clamp") {
            if (!compileExpr(argOr("x", "0", ValueKind::Number), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("min", "0", ValueKind::Number), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("max", "1", ValueKind::Number), srcIdx, errOut)) return false;
            emit(OpCode::Clamp, 0, srcIdx);
            return true;
        }
        if (k == "math.random") {
            if (!compileExpr(argOr("min", "0", ValueKind::Number), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("max", "100", ValueKind::Number), srcIdx, errOut)) return false;
            emit(OpCode::Random, 0, srcIdx);
            return true;
        }
        if (k == "text.concat") {
            if (!compileExpr(argOr("a", "", ValueKind::Text), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("b", "", ValueKind::Text), srcIdx, errOut)) return false;
            emit(OpCode::Concat, 0, srcIdx);
            return true;
        }
        if (k == "text.contains") {
            if (!compileExpr(argOr("text", "", ValueKind::Text), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("needle", "", ValueKind::Text), srcIdx, errOut)) return false;
            emit(OpCode::TextContains, 0, srcIdx);
            return true;
        }
        if (k == "text.case") {
            if (!compileExpr(argOr("text", "", ValueKind::Text), srcIdx, errOut)) return false;
            auto mode = argOr("mode", "upper", ValueKind::Choice).literal;
            emit(mode == "lower" ? OpCode::TextLower : OpCode::TextUpper, 0, srcIdx);
            return true;
        }
        if (k == "text.length") {
            if (!compileExpr(argOr("text", "", ValueKind::Text), srcIdx, errOut)) return false;
            emit(OpCode::TextLength, 0, srcIdx);
            return true;
        }
        if (k == "text.replace") {
            if (!compileExpr(argOr("text", "", ValueKind::Text), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("from", "", ValueKind::Text), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("to", "", ValueKind::Text), srcIdx, errOut)) return false;
            emit(OpCode::TextReplace, 0, srcIdx);
            return true;
        }
        if (k == "text.format_time") {
            if (!compileExpr(argOr("seconds", "0", ValueKind::Number), srcIdx, errOut)) return false;
            emit(OpCode::TextFormatTime, 0, srcIdx);
            return true;
        }
        if (k == "text.split_get") {
            if (!compileExpr(argOr("text", "", ValueKind::Text), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("sep", ",", ValueKind::Text), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("index", "0", ValueKind::Number), srcIdx, errOut)) return false;
            emit(OpCode::TextSplitGet, 0, srcIdx);
            return true;
        }
        if (k == "text.pad_zero") {
            if (!compileExpr(argOr("value", "0", ValueKind::Number), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("width", "3", ValueKind::Number), srcIdx, errOut)) return false;
            emit(OpCode::TextPadZero, 0, srcIdx);
            return true;
        }
        if (k == "math.distance") {
            if (!compileExpr(argOr("x1", "0", ValueKind::Number), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("y1", "0", ValueKind::Number), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("x2", "0", ValueKind::Number), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("y2", "0", ValueKind::Number), srcIdx, errOut)) return false;
            emit(OpCode::MathDistance, 0, srcIdx);
            return true;
        }
        if (k == "math.sin_cos") {
            if (!compileExpr(argOr("deg", "0", ValueKind::Number), srcIdx, errOut)) return false;
            auto fn = argOr("fn", "sin", ValueKind::Choice).literal;
            emit(fn == "cos" ? OpCode::MathCosDeg : OpCode::MathSinDeg, 0, srcIdx);
            return true;
        }
        if (k == "math.remap") {
            if (!compileExpr(argOr("x", "0", ValueKind::Number), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("in_min", "0", ValueKind::Number), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("in_max", "100", ValueKind::Number), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("out_min", "0", ValueKind::Number), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("out_max", "1", ValueKind::Number), srcIdx, errOut)) return false;
            emit(OpCode::MathRemap, 0, srcIdx);
            return true;
        }
        if (k == "control.cooldown_ready") {
            if (!compileExpr(argOr("id", "cd_1", ValueKind::Text), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("seconds", "1.0", ValueKind::Number), srcIdx, errOut)) return false;
            emit(OpCode::CooldownReady, 0, srcIdx);
            return true;
        }
        if (k == "data.list_contains") {
            if (!compileExpr(argOr("list", "items", ValueKind::Text), srcIdx, errOut)) return false;
            if (!compileExpr(argOr("value", "", ValueKind::Text), srcIdx, errOut)) return false;
            emit(OpCode::ListContains, 0, srcIdx);
            return true;
        }

        if (isExpressionShape(def->shape)) {
            for (auto const& p : def->params) {
                if (!compileExpr(argOr(p.name, p.defaultValue, p.kind), srcIdx, errOut)) return false;
            }
            emit(OpCode::CallGeneric, internStr(k), srcIdx);
            return true;
        }

        errOut.error = "Unsupported expression block: " + k;
        return false;
    }

    bool compileBody(std::vector<BlockNode> const& body, CompileResult& errOut) {
        for (auto const& c : body) {
            if (!compileStatement(c, errOut)) return false;
        }
        return true;
    }

    bool compileStatement(BlockNode const& b, CompileResult& errOut) {
        auto const* def = findBlockDef(b.kind);
        if (!def) {
            errOut.error = "Unknown block: " + b.kind;
            errOut.errorBlockId = b.id;
            return false;
        }
        m_prog.capabilities |= def->capabilities;
        uint16_t srcIdx = registerSourceBlock(b.id);
        auto const& k = b.kind;

        if (k == "control.if") {
            if (!compileExpr(inputOrDefault(b, *def, "condition"), srcIdx, errOut)) {
                errOut.errorBlockId = b.id;
                return false;
            }
            size_t jFalse = emit(OpCode::JumpIfFalse, 0, srcIdx);
            if (!compileBody(b.body, errOut)) return false;
            if (!b.elseBody.empty()) {
                size_t jEnd = emit(OpCode::Jump, 0, srcIdx);
                m_prog.code[jFalse].operand = static_cast<int32_t>(m_prog.code.size());
                if (!compileBody(b.elseBody, errOut)) return false;
                m_prog.code[jEnd].operand = static_cast<int32_t>(m_prog.code.size());
            } else {
                m_prog.code[jFalse].operand = static_cast<int32_t>(m_prog.code.size());
            }
            return true;
        }

        // Loop counters live on the fiber stack, so two coroutines running the same
        // loop never share (and corrupt) a counter.
        if (k == "control.repeat") {
            if (!compileExpr(inputOrDefault(b, *def, "count"), srcIdx, errOut)) {
                errOut.errorBlockId = b.id;
                return false;
            }
            emit(OpCode::PushNum, internNum(0.0), srcIdx);
            emit(OpCode::PushNum, internNum(10000.0), srcIdx);
            emit(OpCode::Clamp, 0, srcIdx);
            size_t loopStart = m_prog.code.size();
            emit(OpCode::Dup, 0, srcIdx);
            emit(OpCode::PushNum, internNum(0.5), srcIdx);
            emit(OpCode::CmpGt, 0, srcIdx);
            size_t jExit = emit(OpCode::JumpIfFalse, 0, srcIdx);
            if (!compileBody(b.body, errOut)) return false;
            emit(OpCode::PushNum, internNum(1.0), srcIdx);
            emit(OpCode::Sub, 0, srcIdx);
            emit(OpCode::Jump, static_cast<int32_t>(loopStart), srcIdx);
            m_prog.code[jExit].operand = static_cast<int32_t>(m_prog.code.size());
            emit(OpCode::Pop, 0, srcIdx);
            return true;
        }

        if (k == "control.while_bounded" || k == "control.repeat_until") {
            bool until = (k == "control.repeat_until");
            if (!compileExpr(inputOrDefault(b, *def, "max_iter"), srcIdx, errOut)) {
                errOut.errorBlockId = b.id;
                return false;
            }
            emit(OpCode::PushNum, internNum(1.0), srcIdx);
            emit(OpCode::PushNum, internNum(until ? 1000.0 : 64.0), srcIdx);
            emit(OpCode::Clamp, 0, srcIdx);
            size_t loopStart = m_prog.code.size();
            emit(OpCode::Dup, 0, srcIdx);
            emit(OpCode::PushNum, internNum(0.5), srcIdx);
            emit(OpCode::CmpGt, 0, srcIdx);
            size_t jGuard = emit(OpCode::JumpIfFalse, 0, srcIdx);
            if (!compileExpr(inputOrDefault(b, *def, "condition"), srcIdx, errOut)) {
                errOut.errorBlockId = b.id;
                return false;
            }
            if (until) emit(OpCode::LogicNot, 0, srcIdx);
            size_t jCond = emit(OpCode::JumpIfFalse, 0, srcIdx);
            if (!compileBody(b.body, errOut)) return false;
            emit(OpCode::PushNum, internNum(1.0), srcIdx);
            emit(OpCode::Sub, 0, srcIdx);
            emit(OpCode::Jump, static_cast<int32_t>(loopStart), srcIdx);
            int32_t endPc = static_cast<int32_t>(m_prog.code.size());
            m_prog.code[jGuard].operand = endPc;
            m_prog.code[jCond].operand = endPc;
            emit(OpCode::Pop, 0, srcIdx);
            return true;
        }

        if (k == "control.forever") {
            size_t loopStart = m_prog.code.size();
            if (!compileBody(b.body, errOut)) return false;
            emit(OpCode::YieldFrame, 0, srcIdx);
            emit(OpCode::Jump, static_cast<int32_t>(loopStart), srcIdx);
            return true;
        }

        if (k == "control.for_range") {
            auto varName = inputOrDefault(b, *def, "var").literal;
            if (varName.empty()) varName = "i";
            int32_t varIdx = internStr(varName);
            if (!compileExpr(inputOrDefault(b, *def, "from"), srcIdx, errOut)) { errOut.errorBlockId = b.id; return false; }
            emit(OpCode::StoreVar, varIdx, srcIdx);
            if (!compileExpr(inputOrDefault(b, *def, "to"), srcIdx, errOut)) { errOut.errorBlockId = b.id; return false; }
            if (!compileExpr(inputOrDefault(b, *def, "step"), srcIdx, errOut)) { errOut.errorBlockId = b.id; return false; }
            emit(OpCode::PushNum, internNum(1000.0), srcIdx);
            size_t loopStart = m_prog.code.size();
            emit(OpCode::Dup, 0, srcIdx);
            emit(OpCode::PushNum, internNum(0.5), srcIdx);
            emit(OpCode::CmpGt, 0, srcIdx);
            size_t jGuard = emit(OpCode::JumpIfFalse, 0, srcIdx);
            emit(OpCode::ForCheck, varIdx, srcIdx);
            size_t jCond = emit(OpCode::JumpIfFalse, 0, srcIdx);
            if (!compileBody(b.body, errOut)) return false;
            emit(OpCode::ForStep, varIdx, srcIdx);
            emit(OpCode::PushNum, internNum(1.0), srcIdx);
            emit(OpCode::Sub, 0, srcIdx);
            emit(OpCode::Jump, static_cast<int32_t>(loopStart), srcIdx);
            int32_t endPc = static_cast<int32_t>(m_prog.code.size());
            m_prog.code[jGuard].operand = endPc;
            m_prog.code[jCond].operand = endPc;
            emit(OpCode::Pop, 0, srcIdx);
            emit(OpCode::Pop, 0, srcIdx);
            emit(OpCode::Pop, 0, srcIdx);
            return true;
        }

        if (k == "control.wait_until") {
            // stack: [deadline]
            emit(OpCode::SensorTime, 0, srcIdx);
            if (!compileExpr(inputOrDefault(b, *def, "timeout"), srcIdx, errOut)) { errOut.errorBlockId = b.id; return false; }
            emit(OpCode::PushNum, internNum(0.0), srcIdx);
            emit(OpCode::PushNum, internNum(600.0), srcIdx);
            emit(OpCode::Clamp, 0, srcIdx);
            emit(OpCode::Add, 0, srcIdx);
            size_t loopStart = m_prog.code.size();
            if (!compileExpr(inputOrDefault(b, *def, "condition"), srcIdx, errOut)) { errOut.errorBlockId = b.id; return false; }
            emit(OpCode::LogicNot, 0, srcIdx);
            size_t jDone = emit(OpCode::JumpIfFalse, 0, srcIdx);
            emit(OpCode::Dup, 0, srcIdx);
            emit(OpCode::SensorTime, 0, srcIdx);
            emit(OpCode::CmpGt, 0, srcIdx);
            size_t jTimeout = emit(OpCode::JumpIfFalse, 0, srcIdx);
            emit(OpCode::YieldFrame, 0, srcIdx);
            emit(OpCode::Jump, static_cast<int32_t>(loopStart), srcIdx);
            int32_t endPc = static_cast<int32_t>(m_prog.code.size());
            m_prog.code[jDone].operand = endPc;
            m_prog.code[jTimeout].operand = endPc;
            emit(OpCode::Pop, 0, srcIdx);
            return true;
        }

        if (k == "control.wait_frame") {
            emit(OpCode::YieldFrame, 0, srcIdx);
            return true;
        }

        if (k == "control.stop") {
            emit(OpCode::Halt, 0, srcIdx);
            return true;
        }

        if (k == "control.wait") {
            if (!compileExpr(inputOrDefault(b, *def, "seconds"), srcIdx, errOut)) return false;
            emit(OpCode::WaitSeconds, 0, srcIdx);
            return true;
        }

        if (k == "control.broadcast") {
            if (!compileExpr(inputOrDefault(b, *def, "signal"), srcIdx, errOut)) return false;
            emit(OpCode::BroadcastSignal, 0, srcIdx);
            return true;
        }

        if (k == "data.set_var") {
            auto name = inputOrDefault(b, *def, "name").literal;
            if (!compileExpr(inputOrDefault(b, *def, "value"), srcIdx, errOut)) return false;
            emit(OpCode::StoreVar, internStr(name), srcIdx);
            return true;
        }

        if (k == "data.inc_var") {
            auto name = inputOrDefault(b, *def, "name").literal;
            if (!compileExpr(inputOrDefault(b, *def, "delta"), srcIdx, errOut)) return false;
            emit(OpCode::IncVar, internStr(name), srcIdx);
            return true;
        }

        if (k == "data.toggle_var") {
            auto name = inputOrDefault(b, *def, "name").literal;
            emit(OpCode::ToggleVar, internStr(name), srcIdx);
            return true;
        }

        if (k == "data.list_push") {
            if (!compileExpr(inputOrDefault(b, *def, "list"), srcIdx, errOut)) return false;
            if (!compileExpr(inputOrDefault(b, *def, "value"), srcIdx, errOut)) return false;
            emit(OpCode::ListPush, 0, srcIdx);
            return true;
        }

        if (k == "data.list_clear") {
            if (!compileExpr(inputOrDefault(b, *def, "list"), srcIdx, errOut)) return false;
            emit(OpCode::ListClear, 0, srcIdx);
            return true;
        }

        if (k == "data.save_persist") {
            if (!compileExpr(inputOrDefault(b, *def, "key"), srcIdx, errOut)) return false;
            if (!compileExpr(inputOrDefault(b, *def, "value"), srcIdx, errOut)) return false;
            emit(OpCode::StorePersist, 0, srcIdx);
            return true;
        }

        auto emitCall = [&](OpCode op, std::initializer_list<char const*> paramNames) -> bool {
            for (char const* p : paramNames) {
                if (!compileExpr(inputOrDefault(b, *def, p), srcIdx, errOut)) {
                    errOut.errorBlockId = b.id;
                    return false;
                }
            }
            emit(op, 0, srcIdx);
            return true;
        };

        // Scene & Asset syscalls
        if (k == "asset.spawn") {
            return emitCall(OpCode::CallAssetSpawn, {
                "id", "sprite", "layer", "x", "y", "scale", "rotation",
                "opacity", "color", "z_order", "group", "as_button"
            });
        }
        if (k == "data.list_remove_at") return emitCall(OpCode::ListRemoveAt, {"list", "index"});
        if (k == "asset.move")         return emitCall(OpCode::CallAssetMove, {"target", "x", "y", "duration"});
        if (k == "asset.move_by")      return emitCall(OpCode::CallAssetMoveBy, {"target", "dx", "dy", "duration"});
        if (k == "asset.scale")        return emitCall(OpCode::CallAssetScale, {"target", "scale", "duration"});
        if (k == "asset.rotate")       return emitCall(OpCode::CallAssetRotate, {"target", "angle", "duration"});
        if (k == "asset.tint")         return emitCall(OpCode::CallAssetTint, {"target", "color", "opacity"});
        if (k == "asset.set_visible")  return emitCall(OpCode::CallAssetVisible, {"target", "visible"});
        if (k == "asset.set_button")   return emitCall(OpCode::CallAssetSetButton, {"id", "as_button"});
        if (k == "asset.set_z")        return emitCall(OpCode::CallAssetSetZ, {"target", "z_order"});
        if (k == "asset.set_sprite")   return emitCall(OpCode::CallAssetSetSprite, {"id", "sprite"});
        if (k == "asset.label")        return emitCall(OpCode::CallAssetLabel, {"id", "text", "layer", "x", "y", "scale", "color", "font"});
        if (k == "asset.animate_loop") return emitCall(OpCode::CallAssetAnimate, {"target", "anim", "speed"});
        if (k == "asset.remove")       return emitCall(OpCode::CallAssetRemove, {"target"});
        if (k == "scene.modify_node")  return emitCall(OpCode::CallSceneModifyNode, {"node_id", "dx", "dy", "scale", "opacity", "visible", "color"});
        if (k == "scene.restore_node") return emitCall(OpCode::CallSceneRestoreNode, {"node_id"});
        if (k == "scene.goto_layer")   return emitCall(OpCode::CallSceneGotoLayer, {"layer"});

        // Standard syscalls
        if (k == "ui.notify")                   return emitCall(OpCode::CallNotify, {"text", "style"});
        if (k == "ui.banner")                   return emitCall(OpCode::CallBanner, {"title", "subtitle", "color", "duration"});
        if (k == "ui.hud_text")                 return emitCall(OpCode::CallHudText, {"id", "text", "anchor", "color", "scale"});
        if (k == "ui.hud_bar")                  return emitCall(OpCode::CallHudBar, {"id", "label", "value", "max", "anchor", "color"});
        if (k == "ui.hud_animate")              return emitCall(OpCode::CallHudAnimate, {"id", "anim"});
        if (k == "ui.hud_remove")               return emitCall(OpCode::CallHudRemove, {"id"});
        if (k == "ui.clear_huds")               return emitCall(OpCode::CallClearHuds, {});
        if (k == "ui.floating_text")            return emitCall(OpCode::CallFloatingText, {"text", "x", "y", "color", "duration"});
        if (k == "ui.progress_toast")           return emitCall(OpCode::CallProgressToast, {"title", "value", "max"});
        if (k == "ui.menu_button")              return emitCall(OpCode::CallMenuButton, {"button_id", "label", "layer"});
        if (k == "ui.hud_opacity")              return emitCall(OpCode::CallHudOpacity, {"opacity"});
        if (k == "ui.alert")                    return emitCall(OpCode::CallAlert, {"title", "message"});
        if (k == "visual.screen_tint")          return emitCall(OpCode::CallScreenTint, {"color", "opacity", "duration"});
        if (k == "visual.flash")                return emitCall(OpCode::CallFlash, {"color", "opacity", "duration"});
        if (k == "visual.camera_shake")         return emitCall(OpCode::CallCameraShake, {"intensity", "duration"});
        if (k == "visual.camera_zoom")          return emitCall(OpCode::CallCameraZoom, {"zoom", "duration"});
        if (k == "visual.shader_fx")            return emitCall(OpCode::CallShaderFx, {"effect", "intensity", "duration"});
        if (k == "visual.vignette_pulse")       return emitCall(OpCode::CallVignettePulse, {"color", "intensity", "duration"});
        if (k == "visual.chromatic_burst")      return emitCall(OpCode::CallChromaticBurst, {"intensity", "duration"});
        if (k == "visual.particles")            return emitCall(OpCode::CallParticles, {"preset", "count", "color"});
        if (k == "visual.confetti_at")          return emitCall(OpCode::CallConfettiAt, {"preset", "x", "y", "count", "color"});
        if (k == "visual.rainbow_hud")          return emitCall(OpCode::CallRainbowHud, {"enabled", "speed"});
        if (k == "visual.clear_fx")             return emitCall(OpCode::CallClearFx, {});
        if (k == "audio.play_sfx")              return emitCall(OpCode::CallPlaySfx, {"sound", "volume", "pitch"});
        if (k == "audio.music_volume")          return emitCall(OpCode::CallMusicVolume, {"volume"});
        if (k == "audio.sfx_volume")            return emitCall(OpCode::CallSfxVolume, {"volume"});
        if (k == "audio.music_pitch")           return emitCall(OpCode::CallMusicPitch, {"pitch"});
        if (k == "audio.reset_mix")             return emitCall(OpCode::CallResetAudioMix, {});
        if (k == "gameplay.set_timescale")      return emitCall(OpCode::CallSetTimeScale, {"scale"});
        if (k == "gameplay.set_player_scale")   return emitCall(OpCode::CallSetPlayerScale, {"scale"});
        if (k == "gameplay.set_gravity_mult")   return emitCall(OpCode::CallSetGravityMult, {"mult"});
        if (k == "gameplay.set_player_tint")    return emitCall(OpCode::CallSetPlayerTint, {"color"});
        if (k == "gameplay.set_player_opacity") return emitCall(OpCode::CallSetPlayerOpacity, {"opacity"});
        if (k == "gameplay.reset_sandbox")      return emitCall(OpCode::CallResetSandbox, {});
        if (k == "paimon.pet_react")            return emitCall(OpCode::CallPetReact, {"mood"});
        if (k == "paimon.pet_say")              return emitCall(OpCode::CallPetSay, {"text"});
        if (k == "paimon.copy_clipboard")       return emitCall(OpCode::CallCopyClipboard, {"text"});
        if (k == "paimon.open_hub_tab")         return emitCall(OpCode::CallOpenHubTab, {"tab"});
        if (k == "paimon.log")                  return emitCall(OpCode::CallLog, {"message"});

        if (def->shape == BlockShape::Command) {
            for (auto const& p : def->params) {
                if (!compileExpr(inputOrDefault(b, *def, p.name), srcIdx, errOut)) {
                    errOut.errorBlockId = b.id;
                    return false;
                }
            }
            emit(OpCode::CallGeneric, internStr(k), srcIdx);
            return true;
        }

        errOut.error = "Unsupported statement block: " + k;
        errOut.errorBlockId = b.id;
        return false;
    }
};

} // namespace

CompileResult compilePmod(PmodDocument const& doc) {
    CompilerState state(doc);
    return state.run();
}

} // namespace paimon::mods
