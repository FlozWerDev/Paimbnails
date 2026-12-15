#include "PaiVM.hpp"
#include <exception>
#include "PaiBlockCatalog.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace paimon::mods {

namespace {
std::string numToString(double v) {
    if (!std::isfinite(v)) return "0";
    double r = std::round(v);
    if (std::fabs(v - r) < 1e-6 && std::fabs(r) < 9e15) {
        return std::to_string(static_cast<long long>(r));
    }
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2) << v;
    return oss.str();
}

std::string toLowerCopy(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string toUpperCopy(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string formatClockTime(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0.0) seconds = 0.0;
    int totalCs = static_cast<int>(std::floor(seconds * 100.0 + 0.5));
    int mins = totalCs / 6000;
    int secs = (totalCs / 100) % 60;
    int cs = totalCs % 100;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02d:%02d.%02d", mins, secs, cs);
    return buf;
}
} // namespace

bool PaiValue::asBool() const {
    switch (type) {
        case Type::Nil: return false;
        case Type::Bool: return b;
        case Type::Number: return n != 0.0 && std::isfinite(n);
        case Type::Text: return !s.empty() && s != "false" && s != "0";
    }
    return false;
}

double PaiValue::asNum() const {
    switch (type) {
        case Type::Nil: return 0.0;
        case Type::Bool: return b ? 1.0 : 0.0;
        case Type::Number: return std::isfinite(n) ? n : 0.0;
        case Type::Text: {
            char* endPtr = nullptr;
            double d = std::strtod(s.c_str(), &endPtr);
            return (endPtr && endPtr != s.c_str() && std::isfinite(d)) ? d : 0.0;
        }
    }
    return 0.0;
}

std::string PaiValue::asStr() const {
    switch (type) {
        case Type::Nil: return "";
        case Type::Bool: return b ? "true" : "false";
        case Type::Number: return numToString(n);
        case Type::Text: return s;
    }
    return "";
}

bool PaiValue::equals(PaiValue const& other) const {
    if (type == Type::Number || other.type == Type::Number) {
        return std::fabs(asNum() - other.asNum()) < 1e-6;
    }
    if (type == Type::Bool && other.type == Type::Bool) return b == other.b;
    return asStr() == other.asStr();
}

PaiVMInstance::PaiVMInstance(PaiProgram program)
    : m_program(std::move(program))
    , m_milestoneTriggered(m_program.handlers.size(), false)
    , m_intervalAccum(m_program.handlers.size(), 0.f)
    , m_timeoutFired(m_program.handlers.size(), false)
    , m_internalFn(m_program.strPool.size(), static_cast<int16_t>(-2)) {
    for (auto const& s : m_program.settings) m_settingValues[s.key] = normalizeSettingValue(s, s.defaultValue);
    uint32_t seed = 2166136261u;
    for (unsigned char c : m_program.manifest.id) { seed ^= c; seed *= 16777619u; }
    m_rngState = seed ? seed : 0xCAFEBABEu;
}

void PaiVMInstance::setSettingValue(std::string const& key, std::string const& value) {
    for (auto const& s : m_program.settings) {
        if (s.key == key) {
            m_settingValues[key] = normalizeSettingValue(s, value);
            return;
        }
    }
    // Unknown keys (removed settings) are ignored so stale state cannot grow the map.
}

std::string PaiVMInstance::getSettingValue(std::string const& key) const {
    auto it = m_settingValues.find(key);
    return it == m_settingValues.end() ? "" : it->second;
}

void PaiVMInstance::loadPersistMap(std::map<std::string, std::string> const& map) {
    m_persist.clear();
    m_persistBytes = 0;
    for (auto const& [k, v] : map) {
        size_t delta = k.size() + v.size();
        if (m_persistBytes + delta > kMaxPersistBytes) break;
        m_persist[k] = v;
        m_persistBytes += delta;
    }
    m_persistDirty = false;
}

void PaiVMInstance::resetAttemptMilestones() {
    std::fill(m_milestoneTriggered.begin(), m_milestoneTriggered.end(), false);
}

void PaiVMInstance::clearFault() {
    m_stats.faulted = false;
    m_stats.faultBlockId.clear();
    m_stats.faultReason.clear();
    if (!m_running) {
        m_fibers.clear();
        m_pendingFibers.clear();
    }
    m_stats.activeFibers = 0;
}

void PaiVMInstance::forceFault(std::string const& reason, IKernelHost& host) {
    if (m_stats.faulted) return;
    fault(m_stats.lastExecutedBlockId, reason, host);
}

void PaiVMInstance::spawnFiber(uint32_t entryPc, KernelEventPayload const* evt) {
    // Never touch m_fibers while a fiber is executing: host calls can re-enter the VM
    // (signals, scene changes) and a reallocation would leave dangling references.
    if (m_fibers.size() + m_pendingFibers.size() >= kMaxFibers) {
        ++m_stats.droppedFibers;
        return;
    }
    Fiber f;
    f.pc = entryPc;
    f.stack.reserve(8);
    if (evt) {
        f.evtText = evt->valueText.empty() ? evt->textParam : evt->valueText;
        f.evtNum = evt->numParam;
    }
    if (m_running) m_pendingFibers.push_back(std::move(f));
    else m_fibers.push_back(std::move(f));
}

namespace {
bool textFilteredEvent(uint64_t bit) {
    return bit == EVT_BUTTON_CLICKED || bit == EVT_KEY_PRESSED || bit == EVT_CUSTOM_SIGNAL
        || bit == EVT_MODE_CHANGED || bit == EVT_SCENE_CHANGED || bit == EVT_SETTING_CHANGED
        || bit == EVT_GLOBAL_SIGNAL;
}
} // namespace

void PaiVMInstance::dispatchEvent(KernelEventPayload const& evt, IKernelHost& host) {
    if (m_stats.faulted) return;
    if ((m_program.subscribedEvents & evt.eventBit) == 0) return;

    if (evt.eventBit == EVT_PLAY_STARTED || evt.eventBit == EVT_PLAYER_DIED || evt.eventBit == EVT_ATTEMPT_STARTED) {
        resetAttemptMilestones();
    }

    bool const filtered = textFilteredEvent(evt.eventBit);
    std::string const evtLower = filtered ? toLowerCopy(evt.textParam) : std::string();
    for (size_t i = 0; i < m_program.handlers.size(); ++i) {
        auto const& h = m_program.handlers[i];
        if (h.eventBit != evt.eventBit) continue;
        if (filtered && !h.filterText.empty() && toLowerCopy(h.filterText) != evtLower) continue;
        if (h.eventBit == EVT_PERCENT_REACHED) {
            if (m_milestoneTriggered[i] || evt.numParam < h.filterNumber) continue;
            m_milestoneTriggered[i] = true;
        }
        spawnFiber(h.entryPc, &evt);
    }

    if (!m_running && !m_fibers.empty()) runFibers(host);
}

void PaiVMInstance::tick(float dt, IKernelHost& host) {
    if (m_stats.faulted || m_running) return;
    if (dt > 0.f && std::isfinite(dt)) {
        dt = std::min(dt, 1.0f);
        m_lastDt = dt;
        m_uptimeSec += static_cast<double>(dt);
        for (auto& f : m_fibers) {
            if (f.waitRemaining > 0.f) f.waitRemaining = std::max(0.f, f.waitRemaining - dt);
        }
        if ((m_program.subscribedEvents & (EVT_INTERVAL | EVT_TIMEOUT)) != 0) {
            for (size_t i = 0; i < m_program.handlers.size(); ++i) {
                auto const& h = m_program.handlers[i];
                if (h.eventBit == EVT_INTERVAL) {
                    float period = static_cast<float>(std::clamp(h.filterNumber, 0.1, 300.0));
                    m_intervalAccum[i] += dt;
                    if (m_intervalAccum[i] >= period) {
                        m_intervalAccum[i] = std::fmod(m_intervalAccum[i], period);
                        spawnFiber(h.entryPc);
                    }
                } else if (h.eventBit == EVT_TIMEOUT && !m_timeoutFired[i]) {
                    if (m_uptimeSec >= h.filterNumber) {
                        m_timeoutFired[i] = true;
                        spawnFiber(h.entryPc);
                    }
                }
            }
        }
    }
    if (!m_fibers.empty()) runFibers(host);
}

void PaiVMInstance::runFibers(IKernelHost& host) {
    if (m_running) return; // re-entrant call: the outer loop picks up pending fibers
    m_running = true;
    m_sensorSnapshotValid = false;
    m_sensorHost = nullptr;
    struct RunningGuard {
        PaiVMInstance* self;
        ~RunningGuard() {
            self->m_running = false;
            if (std::uncaught_exceptions() > 0) {
                self->m_fibers.clear();
                self->m_pendingFibers.clear();
            }
        }
    } runningGuard{this};
    auto t0 = std::chrono::steady_clock::now();
    uint32_t opsBudget = kMaxOpsPerTick;
    ++m_stats.totalTicks;

    for (int pass = 0; pass < 8 && !m_stats.faulted; ++pass) {
        // Index-based loop: m_fibers is never resized while a fiber runs.
        for (size_t idx = 0; idx < m_fibers.size() && !m_stats.faulted; ++idx) {
            if (m_fibers[idx].finished || m_fibers[idx].waitRemaining > 0.f) continue;

            while (!m_stats.faulted) {
                Fiber& f = m_fibers[idx];
                if (f.finished || f.waitRemaining > 0.f) break;
                if (opsBudget == 0) {
                    fault(blockIdForPc(f.pc), "Watchdog: exceeded 10,000 opcodes in one tick", host);
                    break;
                }
                if ((opsBudget & 255u) == 0) {
                    auto elapsedUs = static_cast<uint32_t>(
                        std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now() - t0).count());
                    if (elapsedUs > kMaxTickMicros) {
                        fault(blockIdForPc(f.pc), "Watchdog: exceeded 1.5ms frame budget", host);
                        break;
                    }
                }
                uint32_t pcBefore = f.pc;
                bool cont = stepFiber(f, host, opsBudget);
                if (!m_stepFault.empty()) {
                    std::string reason = std::move(m_stepFault);
                    m_stepFault.clear();
                    fault(blockIdForPc(pcBefore), reason, host);
                    break;
                }
                if (!cont) break;
            }
        }
        if (m_stats.faulted) break;

        m_fibers.erase(
            std::remove_if(m_fibers.begin(), m_fibers.end(), [](Fiber const& f) { return f.finished; }),
            m_fibers.end());

        if (m_pendingFibers.empty()) break;
        for (auto& pf : m_pendingFibers) m_fibers.push_back(std::move(pf));
        m_pendingFibers.clear();
    }

    if (m_stats.faulted) {
        m_fibers.clear();
        m_pendingFibers.clear();
    } else if (!m_pendingFibers.empty()) {
        // Still pending after the pass limit: run them next tick.
        for (auto& pf : m_pendingFibers) m_fibers.push_back(std::move(pf));
        m_pendingFibers.clear();
    }

    auto elapsedUs = static_cast<uint32_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - t0).count());
    m_stats.lastTickMicros = elapsedUs;
    m_stats.peakTickMicros = std::max(m_stats.peakTickMicros, elapsedUs);
    m_stats.activeFibers = static_cast<uint32_t>(m_fibers.size());
    m_stats.lastTickOps = kMaxOpsPerTick - opsBudget;
    if (m_lastSrcIdx < m_program.sourceBlockIds.size()) {
        m_stats.lastExecutedBlockId = m_program.sourceBlockIds[m_lastSrcIdx];
    }
}

void PaiVMInstance::fault(std::string const& blockId, std::string const& reason, IKernelHost& host) {
    if (m_stats.faulted) return;
    m_stats.faulted = true;
    m_stats.faultBlockId = blockId;
    m_stats.faultReason = reason;
    // Fibers are cleared by runFibers once no fiber reference is alive.
    if (!m_running) {
        m_fibers.clear();
        m_pendingFibers.clear();
    }
    m_stats.activeFibers = 0;
    host.onModFault(m_program.manifest.id, blockId, reason);
}

PaiValue PaiVMInstance::pop(Fiber& f) {
    if (f.stack.empty()) return PaiValue::nil();
    PaiValue v = std::move(f.stack.back());
    f.stack.pop_back();
    return v;
}

void PaiVMInstance::push(Fiber& f, PaiValue v) {
    if (f.stack.size() < kMaxStackDepth) f.stack.push_back(std::move(v));
    else if (m_stepFault.empty()) m_stepFault = "Stack overflow (expression too deep)";
}

double PaiVMInstance::nextRandom01() {
    uint32_t x = m_rngState;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    m_rngState = x ? x : 1u;
    return static_cast<double>(m_rngState) / static_cast<double>(0xFFFFFFFFu);
}

std::string PaiVMInstance::blockIdForPc(uint32_t pc) const {
    if (pc < m_program.code.size()) {
        uint16_t idx = m_program.code[pc].sourceBlockIdx;
        if (idx < m_program.sourceBlockIds.size()) return m_program.sourceBlockIds[idx];
    }
    return {};
}

KernelSensorSnapshot const& PaiVMInstance::sensorSnapshot(IKernelHost& host) {
    if (!m_sensorSnapshotValid || m_sensorHost != &host) {
        m_sensorSnapshot = host.readSensors();
        m_sensorHost = &host;
        m_sensorSnapshotValid = true;
    }
    return m_sensorSnapshot;
}

bool PaiVMInstance::stepFiber(Fiber& f, IKernelHost& host, uint32_t& opsBudget) {
    if (f.pc >= m_program.code.size()) { f.finished = true; return false; }

    Instruction const ins = m_program.code[f.pc++];
    --opsBudget;
    ++m_stats.totalOps;
    m_lastSrcIdx = ins.sourceBlockIdx;

    auto const& modId = m_program.manifest.id;
    auto strAt = [&](int32_t idx) -> std::string const& {
        static std::string const kEmpty;
        if (idx < 0 || static_cast<size_t>(idx) >= m_program.strPool.size()) return kEmpty;
        return m_program.strPool[static_cast<size_t>(idx)];
    };
    auto sensors = [&]() -> KernelSensorSnapshot const& {
        return sensorSnapshot(host);
    };

    switch (ins.op) {
        case OpCode::Nop: break;
        case OpCode::PushNil: push(f, PaiValue::nil()); break;
        case OpCode::PushBool: push(f, PaiValue::fromBool(ins.operand != 0)); break;
        case OpCode::PushNum: {
            double v = (ins.operand >= 0 && static_cast<size_t>(ins.operand) < m_program.numPool.size())
                ? m_program.numPool[static_cast<size_t>(ins.operand)] : 0.0;
            push(f, PaiValue::fromNum(v));
            break;
        }
        case OpCode::PushStr: push(f, PaiValue::fromStr(strAt(ins.operand))); break;
        case OpCode::Pop: (void)pop(f); break;
        case OpCode::Dup: {
            PaiValue top = f.stack.empty() ? PaiValue::nil() : f.stack.back();
            push(f, std::move(top));
            break;
        }

        case OpCode::CmpEq:  { auto b = pop(f); auto a = pop(f); push(f, PaiValue::fromBool(a.equals(b))); break; }
        case OpCode::CmpNeq: { auto b = pop(f); auto a = pop(f); push(f, PaiValue::fromBool(!a.equals(b))); break; }
        case OpCode::CmpGt:  { auto b = pop(f); auto a = pop(f); push(f, PaiValue::fromBool(a.asNum() > b.asNum())); break; }
        case OpCode::CmpGe:  { auto b = pop(f); auto a = pop(f); push(f, PaiValue::fromBool(a.asNum() >= b.asNum())); break; }
        case OpCode::CmpLt:  { auto b = pop(f); auto a = pop(f); push(f, PaiValue::fromBool(a.asNum() < b.asNum())); break; }
        case OpCode::CmpLe:  { auto b = pop(f); auto a = pop(f); push(f, PaiValue::fromBool(a.asNum() <= b.asNum())); break; }
        case OpCode::LogicAnd: { auto b = pop(f); auto a = pop(f); push(f, PaiValue::fromBool(a.asBool() && b.asBool())); break; }
        case OpCode::LogicOr:  { auto b = pop(f); auto a = pop(f); push(f, PaiValue::fromBool(a.asBool() || b.asBool())); break; }
        case OpCode::LogicNot: { auto a = pop(f); push(f, PaiValue::fromBool(!a.asBool())); break; }

        case OpCode::Add: { auto b = pop(f); auto a = pop(f); push(f, PaiValue::fromNum(a.asNum() + b.asNum())); break; }
        case OpCode::Sub: { auto b = pop(f); auto a = pop(f); push(f, PaiValue::fromNum(a.asNum() - b.asNum())); break; }
        case OpCode::Mul: { auto b = pop(f); auto a = pop(f); push(f, PaiValue::fromNum(a.asNum() * b.asNum())); break; }
        case OpCode::Div: {
            auto b = pop(f); auto a = pop(f);
            double denom = b.asNum();
            push(f, PaiValue::fromNum(std::fabs(denom) < 1e-9 ? 0.0 : (a.asNum() / denom)));
            break;
        }
        case OpCode::Mod: {
            auto b = pop(f); auto a = pop(f);
            double denom = b.asNum();
            push(f, PaiValue::fromNum(std::fabs(denom) < 1e-9 ? 0.0 : std::fmod(a.asNum(), denom)));
            break;
        }
        case OpCode::MathMin:   { auto b = pop(f); auto a = pop(f); push(f, PaiValue::fromNum(std::min(a.asNum(), b.asNum()))); break; }
        case OpCode::MathMax:   { auto b = pop(f); auto a = pop(f); push(f, PaiValue::fromNum(std::max(a.asNum(), b.asNum()))); break; }
        case OpCode::MathPow:   { auto b = pop(f); auto a = pop(f); double r = std::pow(a.asNum(), std::clamp(b.asNum(), -10.0, 10.0)); push(f, PaiValue::fromNum(std::isfinite(r) ? r : 0.0)); break; }
        case OpCode::MathSin:   { push(f, PaiValue::fromNum(std::sin(pop(f).asNum()))); break; }
        case OpCode::MathCos:   { push(f, PaiValue::fromNum(std::cos(pop(f).asNum()))); break; }
        case OpCode::MathAbs:   { push(f, PaiValue::fromNum(std::fabs(pop(f).asNum()))); break; }
        case OpCode::MathRound: { push(f, PaiValue::fromNum(std::round(pop(f).asNum()))); break; }
        case OpCode::MathFloor: { push(f, PaiValue::fromNum(std::floor(pop(f).asNum()))); break; }
        case OpCode::MathSqrt:  { push(f, PaiValue::fromNum(std::sqrt(std::max(0.0, pop(f).asNum())))); break; }
        case OpCode::MathLerp: {
            auto t = std::clamp(pop(f).asNum(), 0.0, 1.0);
            auto b = pop(f).asNum();
            auto a = pop(f).asNum();
            push(f, PaiValue::fromNum(a + (b - a) * t));
            break;
        }
        case OpCode::MathDistance: {
            double y2 = pop(f).asNum(), x2 = pop(f).asNum(), y1 = pop(f).asNum(), x1 = pop(f).asNum();
            push(f, PaiValue::fromNum(std::hypot(x2 - x1, y2 - y1)));
            break;
        }
        case OpCode::MathSinDeg: {
            double deg = pop(f).asNum();
            push(f, PaiValue::fromNum(std::sin(deg * 0.017453292519943295)));
            break;
        }
        case OpCode::MathCosDeg: {
            double deg = pop(f).asNum();
            push(f, PaiValue::fromNum(std::cos(deg * 0.017453292519943295)));
            break;
        }
        case OpCode::MathRemap: {
            double outMax = pop(f).asNum(), outMin = pop(f).asNum();
            double inMax = pop(f).asNum(), inMin = pop(f).asNum(), x = pop(f).asNum();
            double span = inMax - inMin;
            double t = (std::fabs(span) > 1e-9) ? ((x - inMin) / span) : 0.0;
            push(f, PaiValue::fromNum(outMin + (outMax - outMin) * t));
            break;
        }
        case OpCode::Clamp: {
            auto mx = pop(f).asNum(); auto mn = pop(f).asNum(); auto x = pop(f).asNum();
            if (mn > mx) std::swap(mn, mx);
            push(f, PaiValue::fromNum(std::clamp(x, mn, mx)));
            break;
        }
        case OpCode::Random: {
            auto mx = pop(f).asNum(); auto mn = pop(f).asNum();
            if (mn > mx) std::swap(mn, mx);
            push(f, PaiValue::fromNum(mn + nextRandom01() * (mx - mn)));
            break;
        }
        case OpCode::Concat: {
            auto b = pop(f); auto a = pop(f);
            std::string joined = a.asStr() + b.asStr();
            if (joined.size() > 512) joined.resize(512);
            push(f, PaiValue::fromStr(std::move(joined)));
            break;
        }
        case OpCode::TextContains: {
            auto needle = toLowerCopy(pop(f).asStr());
            auto hay = toLowerCopy(pop(f).asStr());
            push(f, PaiValue::fromBool(!needle.empty() && hay.find(needle) != std::string::npos));
            break;
        }
        case OpCode::TextUpper:  { push(f, PaiValue::fromStr(toUpperCopy(pop(f).asStr()))); break; }
        case OpCode::TextLower:  { push(f, PaiValue::fromStr(toLowerCopy(pop(f).asStr()))); break; }
        case OpCode::TextLength: { push(f, PaiValue::fromNum(static_cast<double>(pop(f).asStr().size()))); break; }
        case OpCode::TextReplace: {
            auto to = pop(f).asStr(); auto from = pop(f).asStr(); auto txt = pop(f).asStr();
            if (!from.empty()) {
                size_t pos = 0;
                int guard = 0;
                while ((pos = txt.find(from, pos)) != std::string::npos && ++guard < 64 && txt.size() < 512) {
                    txt.replace(pos, from.size(), to);
                    pos += to.size();
                }
            }
            if (txt.size() > 512) txt.resize(512);
            push(f, PaiValue::fromStr(std::move(txt)));
            break;
        }
        case OpCode::TextFormatTime: {
            push(f, PaiValue::fromStr(formatClockTime(pop(f).asNum())));
            break;
        }
        case OpCode::TextSplitGet: {
            int idx = static_cast<int>(pop(f).asNum());
            auto sep = pop(f).asStr();
            auto txt = pop(f).asStr();
            if (idx < 0 || sep.empty()) {
                push(f, idx == 0 ? PaiValue::fromStr(txt) : PaiValue::fromStr(""));
                break;
            }
            size_t pos = 0;
            int cur = 0;
            std::string found;
            while (true) {
                size_t next = txt.find(sep, pos);
                if (cur == idx) {
                    found = (next == std::string::npos) ? txt.substr(pos) : txt.substr(pos, next - pos);
                    break;
                }
                if (next == std::string::npos) break;
                pos = next + sep.size();
                ++cur;
            }
            push(f, PaiValue::fromStr(std::move(found)));
            break;
        }
        case OpCode::TextPadZero: {
            int width = static_cast<int>(std::clamp(pop(f).asNum(), 1.0, 12.0));
            long long val = static_cast<long long>(std::llround(pop(f).asNum()));
            bool neg = val < 0;
            std::string digits = std::to_string(neg ? -val : val);
            if (static_cast<int>(digits.size()) < width) {
                digits.insert(0, static_cast<size_t>(width - static_cast<int>(digits.size())), '0');
            }
            if (neg) digits.insert(0, 1, '-');
            push(f, PaiValue::fromStr(std::move(digits)));
            break;
        }
        case OpCode::CooldownReady: {
            double sec = std::clamp(pop(f).asNum(), 0.05, 3600.0);
            auto id = pop(f).asStr();
            if (id.empty()) { push(f, PaiValue::fromBool(false)); break; }
            auto it = m_cooldownLastSec.find(id);
            if (it == m_cooldownLastSec.end() || (m_uptimeSec - it->second) >= sec) {
                if (m_cooldownLastSec.size() < 64 || it != m_cooldownLastSec.end()) {
                    m_cooldownLastSec[id] = m_uptimeSec;
                }
                push(f, PaiValue::fromBool(true));
            } else {
                push(f, PaiValue::fromBool(false));
            }
            break;
        }

        case OpCode::Jump:
            f.pc = static_cast<uint32_t>(std::max(0, ins.operand));
            break;
        case OpCode::JumpIfFalse: {
            auto cond = pop(f);
            if (!cond.asBool()) f.pc = static_cast<uint32_t>(std::max(0, ins.operand));
            break;
        }
        case OpCode::WaitSeconds: {
            double sec = std::clamp(pop(f).asNum(), 0.0, 60.0);
            if (sec > 0.0) { f.waitRemaining = static_cast<float>(sec); return false; }
            break;
        }
        case OpCode::YieldFrame:
            f.waitRemaining = 1e-6f; // resumes on the next tick
            return false;
        case OpCode::ForCheck: {
            // stack: [... to, step, guard]
            if (f.stack.size() < 3) { push(f, PaiValue::fromBool(false)); break; }
            double to = f.stack[f.stack.size() - 3].asNum();
            double step = f.stack[f.stack.size() - 2].asNum();
            auto const& name = strAt(ins.operand);
            auto it = m_vars.find(name);
            double v = it == m_vars.end() ? 0.0 : it->second.asNum();
            push(f, PaiValue::fromBool(step >= 0.0 ? v <= to + 1e-9 : v >= to - 1e-9));
            break;
        }
        case OpCode::ForStep: {
            if (f.stack.size() < 3) break;
            double step = f.stack[f.stack.size() - 2].asNum();
            auto const& name = strAt(ins.operand);
            double cur = m_vars.count(name) ? m_vars[name].asNum() : 0.0;
            if (m_vars.size() < 128 || m_vars.count(name)) m_vars[name] = PaiValue::fromNum(cur + step);
            break;
        }
        case OpCode::BroadcastSignal: {
            auto sig = toLowerCopy(pop(f).asStr());
            KernelEventPayload payload{EVT_CUSTOM_SIGNAL, sig, 0.0, {}};
            for (auto const& h : m_program.handlers) {
                if (h.eventBit == EVT_CUSTOM_SIGNAL && (h.filterText.empty() || toLowerCopy(h.filterText) == sig)) {
                    spawnFiber(h.entryPc, &payload);
                }
            }
            break;
        }

        case OpCode::LoadVar: {
            auto const& name = strAt(ins.operand);
            auto it = m_vars.find(name);
            push(f, it == m_vars.end() ? PaiValue::fromNum(0.0) : it->second);
            break;
        }
        case OpCode::StoreVar: {
            auto const& name = strAt(ins.operand);
            auto v = pop(f);
            if (m_vars.size() < 128 || m_vars.count(name)) m_vars[name] = std::move(v);
            break;
        }
        case OpCode::IncVar: {
            auto const& name = strAt(ins.operand);
            double delta = pop(f).asNum();
            double cur = m_vars.count(name) ? m_vars[name].asNum() : 0.0;
            if (m_vars.size() < 128 || m_vars.count(name)) m_vars[name] = PaiValue::fromNum(cur + delta);
            break;
        }
        case OpCode::ToggleVar: {
            auto const& name = strAt(ins.operand);
            bool cur = m_vars.count(name) ? m_vars[name].asBool() : false;
            if (m_vars.size() < 128 || m_vars.count(name)) m_vars[name] = PaiValue::fromBool(!cur);
            break;
        }
        case OpCode::ListPush: {
            auto val = pop(f); auto listName = pop(f).asStr();
            if (!listName.empty() && (m_lists.size() < 32 || m_lists.count(listName))) {
                auto& vec = m_lists[listName];
                if (vec.size() < kMaxListItems) vec.push_back(std::move(val));
            }
            break;
        }
        case OpCode::ListGet: {
            int idx = static_cast<int>(pop(f).asNum());
            auto listName = pop(f).asStr();
            auto it = m_lists.find(listName);
            if (it != m_lists.end() && idx >= 0 && static_cast<size_t>(idx) < it->second.size()) {
                push(f, it->second[static_cast<size_t>(idx)]);
            } else {
                push(f, PaiValue::nil());
            }
            break;
        }
        case OpCode::ListLen: {
            auto listName = pop(f).asStr();
            auto it = m_lists.find(listName);
            push(f, PaiValue::fromNum(it == m_lists.end() ? 0.0 : static_cast<double>(it->second.size())));
            break;
        }
        case OpCode::ListContains: {
            auto needle = pop(f);
            auto listName = pop(f).asStr();
            bool hit = false;
            if (auto it = m_lists.find(listName); it != m_lists.end()) {
                for (auto const& item : it->second) {
                    if (item.equals(needle)) { hit = true; break; }
                }
            }
            push(f, PaiValue::fromBool(hit));
            break;
        }
        case OpCode::ListRemoveAt: {
            int idx = static_cast<int>(pop(f).asNum());
            auto listName = pop(f).asStr();
            if (auto it = m_lists.find(listName); it != m_lists.end()) {
                if (idx >= 0 && static_cast<size_t>(idx) < it->second.size()) {
                    it->second.erase(it->second.begin() + idx);
                }
            }
            break;
        }
        case OpCode::ListClear: {
            m_lists.erase(pop(f).asStr());
            break;
        }
        case OpCode::LoadSetting: {
            auto const& key = strAt(ins.operand);
            auto valStr = getSettingValue(key);
            std::string type;
            for (auto const& s : m_program.settings) if (s.key == key) type = s.type;
            if (type == "number" || type == "slider") push(f, PaiValue::fromNum(std::strtod(valStr.c_str(), nullptr)));
            else if (type == "bool") push(f, PaiValue::fromBool(valStr == "true" || valStr == "1"));
            else push(f, PaiValue::fromStr(std::move(valStr)));
            break;
        }
        case OpCode::LoadPersist: {
            auto fb = pop(f); auto key = pop(f).asStr();
            if (auto it = m_persist.find(key); it != m_persist.end()) {
                push(f, fb.type == PaiValue::Type::Number
                    ? PaiValue::fromNum(std::strtod(it->second.c_str(), nullptr))
                    : PaiValue::fromStr(it->second));
            } else {
                push(f, std::move(fb));
            }
            break;
        }
        case OpCode::StorePersist: {
            auto valStr = pop(f).asStr(); auto key = pop(f).asStr();
            if (!key.empty() && key.size() <= 64 && valStr.size() <= 4096) {
                size_t oldSz = m_persist.count(key) ? (key.size() + m_persist[key].size()) : 0;
                size_t newSz = key.size() + valStr.size();
                if (m_persistBytes - oldSz + newSz <= kMaxPersistBytes) {
                    m_persistBytes = m_persistBytes - oldSz + newSz;
                    m_persist[key] = std::move(valStr);
                    m_persistDirty = true;
                }
            }
            break;
        }

        // Sensors
        case OpCode::SensorPercent:       push(f, PaiValue::fromNum(sensors().percent)); break;
        case OpCode::SensorBestPercent:   push(f, PaiValue::fromNum(sensors().bestPercent)); break;
        case OpCode::SensorIsNewBest:     push(f, PaiValue::fromBool(sensors().isNewBest)); break;
        case OpCode::SensorAttempts:      push(f, PaiValue::fromNum(sensors().attempts)); break;
        case OpCode::SensorDeathsSession: push(f, PaiValue::fromNum(sensors().deathsSession)); break;
        case OpCode::SensorIsPractice:    push(f, PaiValue::fromBool(sensors().isPractice)); break;
        case OpCode::SensorGamemode:      push(f, PaiValue::fromStr(sensors().gamemode)); break;
        case OpCode::SensorIsMini:        push(f, PaiValue::fromBool(sensors().isMini)); break;
        case OpCode::SensorIsDual:        push(f, PaiValue::fromBool(sensors().isDual)); break;
        case OpCode::SensorIsUpsideDown:  push(f, PaiValue::fromBool(sensors().isUpsideDown)); break;
        case OpCode::SensorLevelName:     push(f, PaiValue::fromStr(sensors().levelName)); break;
        case OpCode::SensorLevelId:       push(f, PaiValue::fromNum(sensors().levelId)); break;
        case OpCode::SensorLevelStars:    push(f, PaiValue::fromNum(sensors().levelStars)); break;
        case OpCode::SensorIsDemon:       push(f, PaiValue::fromBool(sensors().isDemon)); break;
        case OpCode::SensorIsPlatformer:  push(f, PaiValue::fromBool(sensors().isPlatformer)); break;
        case OpCode::SensorPlayerX:       push(f, PaiValue::fromNum(sensors().playerX)); break;
        case OpCode::SensorPlayerY:       push(f, PaiValue::fromNum(sensors().playerY)); break;
        case OpCode::SensorPlayerVelY:    push(f, PaiValue::fromNum(sensors().playerVelY)); break;
        case OpCode::SensorMouseX:        push(f, PaiValue::fromNum(sensors().mouseX)); break;
        case OpCode::SensorMouseY:        push(f, PaiValue::fromNum(sensors().mouseY)); break;
        case OpCode::SensorWinWidth:      push(f, PaiValue::fromNum(sensors().winWidth)); break;
        case OpCode::SensorWinHeight:     push(f, PaiValue::fromNum(sensors().winHeight)); break;
        case OpCode::SensorNodeExists:    push(f, PaiValue::fromBool(host.queryNodeExists(pop(f).asStr()))); break;
        case OpCode::SensorAssetX:        push(f, PaiValue::fromNum(host.queryAssetX(modId, pop(f).asStr()))); break;
        case OpCode::SensorAssetY:        push(f, PaiValue::fromNum(host.queryAssetY(modId, pop(f).asStr()))); break;
        case OpCode::SensorFps:           push(f, PaiValue::fromNum(sensors().fps)); break;
        case OpCode::SensorTime:          push(f, PaiValue::fromNum(m_uptimeSec)); break;
        case OpCode::SensorScreen:        push(f, PaiValue::fromStr(sensors().screen)); break;
        case OpCode::SensorBeatEnergy:    push(f, PaiValue::fromNum(sensors().beatEnergy)); break;
        case OpCode::SensorUsername:      push(f, PaiValue::fromStr(sensors().username)); break;
        case OpCode::SensorIsEditor:      push(f, PaiValue::fromBool(sensors().isEditor)); break;
        case OpCode::SensorTotalModsActive: push(f, PaiValue::fromNum(sensors().totalModsActive)); break;

        // Scene & Asset Syscalls
        case OpCode::CallAssetSpawn: {
            AssetSpawnParams p;
            p.asButton = pop(f).asBool();
            p.group = pop(f).asStr();
            p.zOrder = static_cast<int>(std::clamp(pop(f).asNum(), -100.0, 900.0));
            p.colorHex = pop(f).asStr();
            p.opacity = static_cast<float>(std::clamp(pop(f).asNum(), 0.0, 1.0));
            p.rotation = static_cast<float>(pop(f).asNum());
            p.scale = static_cast<float>(std::clamp(pop(f).asNum(), 0.05, 8.0));
            p.y = static_cast<float>(pop(f).asNum());
            p.x = static_cast<float>(pop(f).asNum());
            p.layer = pop(f).asStr();
            p.sprite = pop(f).asStr();
            p.id = pop(f).asStr();
            host.onAssetSpawn(modId, p);
            break;
        }
        case OpCode::CallAssetMove: {
            auto dur = static_cast<float>(std::clamp(pop(f).asNum(), 0.0, 10.0));
            auto y = static_cast<float>(pop(f).asNum());
            auto x = static_cast<float>(pop(f).asNum());
            auto target = pop(f).asStr();
            host.onAssetMove(modId, target, x, y, dur);
            break;
        }
        case OpCode::CallAssetMoveBy: {
            auto dur = static_cast<float>(std::clamp(pop(f).asNum(), 0.0, 10.0));
            auto dy = static_cast<float>(pop(f).asNum());
            auto dx = static_cast<float>(pop(f).asNum());
            auto target = pop(f).asStr();
            host.onAssetMoveBy(modId, target, dx, dy, dur);
            break;
        }
        case OpCode::CallAssetScale: {
            auto dur = static_cast<float>(std::clamp(pop(f).asNum(), 0.0, 10.0));
            auto scl = static_cast<float>(std::clamp(pop(f).asNum(), 0.05, 8.0));
            auto target = pop(f).asStr();
            host.onAssetScale(modId, target, scl, dur);
            break;
        }
        case OpCode::CallAssetRotate: {
            auto dur = static_cast<float>(std::clamp(pop(f).asNum(), 0.0, 10.0));
            auto ang = static_cast<float>(pop(f).asNum());
            auto target = pop(f).asStr();
            host.onAssetRotate(modId, target, ang, dur);
            break;
        }
        case OpCode::CallAssetTint: {
            auto op = static_cast<float>(std::clamp(pop(f).asNum(), 0.0, 1.0));
            auto col = pop(f).asStr();
            auto target = pop(f).asStr();
            host.onAssetTint(modId, target, col, op);
            break;
        }
        case OpCode::CallAssetVisible: {
            auto vis = pop(f).asBool();
            auto target = pop(f).asStr();
            host.onAssetVisible(modId, target, vis);
            break;
        }
        case OpCode::CallAssetSetButton: {
            auto asBtn = pop(f).asBool();
            auto id = pop(f).asStr();
            host.onAssetSetButton(modId, id, asBtn);
            break;
        }
        case OpCode::CallAssetSetZ: {
            int z = static_cast<int>(std::clamp(pop(f).asNum(), -100.0, 900.0));
            auto target = pop(f).asStr();
            host.onAssetSetZ(modId, target, z);
            break;
        }
        case OpCode::CallAssetSetSprite: {
            auto sprite = pop(f).asStr();
            auto id = pop(f).asStr();
            host.onAssetSetSprite(modId, id, sprite);
            break;
        }
        case OpCode::CallAssetLabel: {
            auto font = pop(f).asStr();
            auto color = pop(f).asStr();
            auto scale = static_cast<float>(std::clamp(pop(f).asNum(), 0.1, 4.0));
            auto y = static_cast<float>(pop(f).asNum());
            auto x = static_cast<float>(pop(f).asNum());
            auto layer = pop(f).asStr();
            auto text = pop(f).asStr();
            auto id = pop(f).asStr();
            host.onAssetLabel(modId, id, text, layer, x, y, scale, color, font);
            break;
        }
        case OpCode::CallAssetAnimate: {
            auto spd = static_cast<float>(std::clamp(pop(f).asNum(), 0.1, 6.0));
            auto anim = pop(f).asStr();
            auto target = pop(f).asStr();
            host.onAssetAnimate(modId, target, anim, spd);
            break;
        }
        case OpCode::CallAssetRemove:
            host.onAssetRemove(modId, pop(f).asStr());
            break;
        case OpCode::CallSceneModifyNode: {
            auto col = pop(f).asStr();
            auto vis = pop(f).asBool();
            auto op = static_cast<float>(std::clamp(pop(f).asNum(), 0.0, 1.0));
            auto scl = static_cast<float>(std::clamp(pop(f).asNum(), 0.05, 5.0));
            auto dy = static_cast<float>(pop(f).asNum());
            auto dx = static_cast<float>(pop(f).asNum());
            auto nodeId = pop(f).asStr();
            host.onSceneModifyNode(modId, nodeId, dx, dy, scl, op, vis, col);
            break;
        }
        case OpCode::CallSceneRestoreNode:
            host.onSceneRestoreNode(modId, pop(f).asStr());
            break;
        case OpCode::CallSceneGotoLayer:
            host.onSceneGotoLayer(modId, pop(f).asStr());
            break;

        // Standard syscalls
        case OpCode::CallNotify: { auto st = pop(f).asStr(); auto tx = pop(f).asStr(); host.onNotify(modId, tx, st); break; }
        case OpCode::CallBanner: {
            auto dur = static_cast<float>(std::clamp(pop(f).asNum(), 0.4, 10.0));
            auto col = pop(f).asStr(); auto sub = pop(f).asStr(); auto title = pop(f).asStr();
            host.onBanner(modId, title, sub, col, dur);
            break;
        }
        case OpCode::CallHudText: {
            auto scale = static_cast<float>(std::clamp(pop(f).asNum(), 0.2, 1.8));
            auto col = pop(f).asStr(); auto anc = pop(f).asStr(); auto txt = pop(f).asStr(); auto id = pop(f).asStr();
            host.onHudText(modId, id, txt, anc, col, scale);
            break;
        }
        case OpCode::CallHudBar: {
            auto col = pop(f).asStr(); auto anc = pop(f).asStr();
            auto mx = static_cast<float>(std::max(0.001, pop(f).asNum()));
            auto val = static_cast<float>(pop(f).asNum());
            auto lbl = pop(f).asStr(); auto id = pop(f).asStr();
            host.onHudBar(modId, id, lbl, val, mx, anc, col);
            break;
        }
        case OpCode::CallHudAnimate: { auto anim = pop(f).asStr(); auto id = pop(f).asStr(); host.onHudAnimate(modId, id, anim); break; }
        case OpCode::CallHudRemove:  { host.onHudRemove(modId, pop(f).asStr()); break; }
        case OpCode::CallClearHuds:  { host.onClearHuds(modId); break; }
        case OpCode::CallFloatingText: {
            auto dur = static_cast<float>(std::clamp(pop(f).asNum(), 0.2, 6.0));
            auto col = pop(f).asStr();
            auto y = static_cast<float>(pop(f).asNum());
            auto x = static_cast<float>(pop(f).asNum());
            auto txt = pop(f).asStr();
            host.onFloatingText(modId, txt, x, y, col, dur);
            break;
        }
        case OpCode::CallProgressToast: {
            double mx = std::max(0.001, pop(f).asNum());
            double val = pop(f).asNum();
            auto title = pop(f).asStr();
            int pct = static_cast<int>(std::clamp((val / mx) * 100.0, 0.0, 100.0) + 0.5);
            host.onNotify(modId, title + ": " + std::to_string(pct) + "%", "info");
            break;
        }
        case OpCode::CallMenuButton: { auto lay = pop(f).asStr(); auto lbl = pop(f).asStr(); auto bid = pop(f).asStr(); host.onMenuButton(modId, bid, lbl, lay); break; }
        case OpCode::CallHudOpacity: { host.onHudOpacity(modId, static_cast<float>(std::clamp(pop(f).asNum(), 0.0, 1.0))); break; }
        case OpCode::CallAlert:      { auto msg = pop(f).asStr(); auto tit = pop(f).asStr(); host.onAlert(modId, tit, msg); break; }
        case OpCode::CallScreenTint: {
            auto dur = static_cast<float>(std::clamp(pop(f).asNum(), 0.0, 30.0));
            auto op = static_cast<float>(std::clamp(pop(f).asNum(), 0.0, 0.85));
            auto col = pop(f).asStr();
            host.onScreenTint(modId, col, op, dur);
            break;
        }
        case OpCode::CallFlash: {
            auto dur = static_cast<float>(std::clamp(pop(f).asNum(), 0.08, 4.0));
            auto op = static_cast<float>(std::clamp(pop(f).asNum(), 0.05, 0.85));
            auto col = pop(f).asStr();
            host.onFlash(modId, col, op, dur);
            break;
        }
        case OpCode::CallCameraShake: {
            auto dur = static_cast<float>(std::clamp(pop(f).asNum(), 0.05, 5.0));
            auto mag = static_cast<float>(std::clamp(pop(f).asNum(), 0.5, 24.0));
            host.onCameraShake(modId, mag, dur);
            break;
        }
        case OpCode::CallCameraZoom: {
            auto dur = static_cast<float>(std::clamp(pop(f).asNum(), 0.1, 10.0));
            auto zoom = static_cast<float>(std::clamp(pop(f).asNum(), 0.75, 1.45));
            host.onCameraZoom(modId, zoom, dur);
            break;
        }
        case OpCode::CallShaderFx: {
            auto dur = static_cast<float>(std::clamp(pop(f).asNum(), 0.0, 30.0));
            auto mag = static_cast<float>(std::clamp(pop(f).asNum(), 0.0, 1.0));
            auto eff = pop(f).asStr();
            host.onShaderFx(modId, eff, mag, dur);
            break;
        }
        case OpCode::CallVignettePulse: {
            auto dur = static_cast<float>(std::clamp(pop(f).asNum(), 0.1, 10.0));
            auto mag = static_cast<float>(std::clamp(pop(f).asNum(), 0.05, 0.85));
            auto col = pop(f).asStr();
            host.onFlash(modId, col, mag * 0.55f, dur);
            break;
        }
        case OpCode::CallChromaticBurst: {
            auto dur = static_cast<float>(std::clamp(pop(f).asNum(), 0.08, 4.0));
            auto mag = static_cast<float>(std::clamp(pop(f).asNum(), 0.1, 1.0));
            host.onShaderFx(modId, "chromatic", mag, dur);
            break;
        }
        case OpCode::CallParticles: {
            auto col = pop(f).asStr();
            int cnt = static_cast<int>(std::clamp(pop(f).asNum(), 6.0, 50.0));
            auto pre = pop(f).asStr();
            host.onParticles(modId, pre, cnt, col);
            break;
        }
        case OpCode::CallConfettiAt: {
            auto col = pop(f).asStr();
            int cnt = static_cast<int>(std::clamp(pop(f).asNum(), 6.0, 50.0));
            auto y = static_cast<float>(pop(f).asNum());
            auto x = static_cast<float>(pop(f).asNum());
            auto pre = pop(f).asStr();
            host.onParticlesAt(modId, pre, x, y, cnt, col);
            break;
        }
        case OpCode::CallRainbowHud: {
            auto spd = static_cast<float>(std::clamp(pop(f).asNum(), 0.2, 6.0));
            auto en = pop(f).asBool();
            host.onRainbowHud(modId, en, spd);
            break;
        }
        case OpCode::CallClearFx:        host.onClearFx(modId); break;
        case OpCode::CallPlaySfx: {
            auto pitch = static_cast<float>(std::clamp(pop(f).asNum(), 0.5, 2.0));
            auto vol = static_cast<float>(std::clamp(pop(f).asNum(), 0.0, 1.0));
            auto snd = pop(f).asStr();
            host.onPlaySfx(modId, snd, vol, pitch);
            break;
        }
        case OpCode::CallMusicVolume:      host.onMusicVolume(modId, static_cast<float>(std::clamp(pop(f).asNum(), 0.0, 1.0))); break;
        case OpCode::CallSfxVolume:        host.onSfxVolume(modId, static_cast<float>(std::clamp(pop(f).asNum(), 0.0, 1.0))); break;
        case OpCode::CallMusicPitch:       host.onMusicPitch(modId, static_cast<float>(std::clamp(pop(f).asNum(), 0.5, 2.0))); break;
        case OpCode::CallResetAudioMix:    host.onResetAudioMix(modId); break;
        case OpCode::CallSetTimeScale:     host.onSetTimeScale(modId, static_cast<float>(std::clamp(pop(f).asNum(), 0.25, 2.5))); break;
        case OpCode::CallSetPlayerScale:   host.onSetPlayerScale(modId, static_cast<float>(std::clamp(pop(f).asNum(), 0.4, 2.2))); break;
        case OpCode::CallSetGravityMult:   host.onSetGravityMult(modId, static_cast<float>(std::clamp(pop(f).asNum(), 0.3, 2.5))); break;
        case OpCode::CallSetPlayerTint:    host.onSetPlayerTint(modId, pop(f).asStr()); break;
        case OpCode::CallSetPlayerOpacity: host.onSetPlayerOpacity(modId, static_cast<float>(std::clamp(pop(f).asNum(), 0.1, 1.0))); break;
        case OpCode::CallResetSandbox:     host.onResetSandbox(modId); break;
        case OpCode::CallPetReact:         host.onPetReact(modId, pop(f).asStr()); break;
        case OpCode::CallPetSay:           host.onPetSay(modId, pop(f).asStr()); break;
        case OpCode::CallCopyClipboard:    host.onCopyClipboard(modId, pop(f).asStr()); break;
        case OpCode::CallOpenHubTab:       host.onOpenHubTab(modId, pop(f).asStr()); break;
        case OpCode::CallLog: {
            auto msg = pop(f).asStr();
            m_stats.recentLogs.push_back(msg);
            while (m_stats.recentLogs.size() > kMaxLogEntries) m_stats.recentLogs.pop_front();
            host.onLog(modId, msg);
            break;
        }
        case OpCode::CallGeneric:
            if (!callGeneric(f, ins.operand, host)) return false;
            break;

        case OpCode::Halt:
            f.finished = true;
            return false;
    }

    return true;
}

} // namespace paimon::mods

namespace paimon::mods {

namespace {

enum InternalFn : int16_t {
    IF_EVENT_TEXT = 0, IF_EVENT_NUMBER, IF_DELTA_TIME, IF_CLOCK,
    IF_XOR, IF_BETWEEN, IF_TERNARY, IF_CHANCE, IF_IS_EMPTY, IF_BOOL,
    IF_NUMBER, IF_RANDOM_INT, IF_ATAN2, IF_ROUND_TO, IF_FUNC, IF_WAVE, IF_SMOOTHSTEP,
    IF_PING_PONG, IF_ANGLE_TO, IF_PERCENT, IF_SNAP, IF_PI,
    IF_SUBSTRING, IF_STARTS_WITH, IF_ENDS_WITH, IF_TRIM, IF_REPEAT, IF_REVERSE, IF_INDEX_OF,
    IF_TO_NUMBER, IF_FORMAT_NUMBER, IF_CHAR_AT, IF_COUNT, IF_JOIN3, IF_NEWLINE,
    IF_RGB, IF_HSV, IF_MIX, IF_RANDOM_COLOR, IF_RAINBOW, IF_BRIGHTNESS, IF_CHANNEL, IF_INVERT,
    IF_LIST_SET, IF_LIST_INSERT, IF_LIST_INDEX_OF, IF_LIST_JOIN, IF_LIST_SUM, IF_LIST_RANDOM,
    IF_LIST_SHUFFLE, IF_LIST_SORT, IF_LIST_FROM_TEXT, IF_VAR_EXISTS, IF_DELETE_VAR,
    IF_PERSIST_HAS, IF_PERSIST_DELETE,
    IF_HOST = -1,
};

int16_t internalFnFor(std::string const& kind) {
    static std::unordered_map<std::string, int16_t> const table = {
        {"sensor.event_text", IF_EVENT_TEXT}, {"sensor.event_number", IF_EVENT_NUMBER},
        {"sensor.delta_time", IF_DELTA_TIME}, {"sensor.clock", IF_CLOCK},
        {"logic.xor", IF_XOR}, {"logic.between", IF_BETWEEN}, {"logic.ternary", IF_TERNARY},
        {"logic.chance", IF_CHANCE}, {"logic.is_empty", IF_IS_EMPTY}, {"logic.bool", IF_BOOL},
        {"math.number", IF_NUMBER}, {"math.random_int", IF_RANDOM_INT}, {"math.atan2", IF_ATAN2},
        {"math.round_to", IF_ROUND_TO}, {"math.func", IF_FUNC}, {"math.wave", IF_WAVE},
        {"math.smoothstep", IF_SMOOTHSTEP}, {"math.ping_pong", IF_PING_PONG}, {"math.angle_to", IF_ANGLE_TO},
        {"math.percent", IF_PERCENT}, {"math.snap", IF_SNAP}, {"math.pi", IF_PI},
        {"text.substring", IF_SUBSTRING}, {"text.starts_with", IF_STARTS_WITH}, {"text.ends_with", IF_ENDS_WITH},
        {"text.trim", IF_TRIM}, {"text.repeat", IF_REPEAT}, {"text.reverse", IF_REVERSE},
        {"text.index_of", IF_INDEX_OF}, {"text.to_number", IF_TO_NUMBER}, {"text.format_number", IF_FORMAT_NUMBER},
        {"text.char_at", IF_CHAR_AT}, {"text.count", IF_COUNT}, {"text.join3", IF_JOIN3}, {"text.newline", IF_NEWLINE},
        {"color.rgb", IF_RGB}, {"color.hsv", IF_HSV}, {"color.mix", IF_MIX}, {"color.random", IF_RANDOM_COLOR},
        {"color.rainbow", IF_RAINBOW}, {"color.brightness", IF_BRIGHTNESS}, {"color.channel", IF_CHANNEL},
        {"color.invert", IF_INVERT},
        {"data.list_set", IF_LIST_SET}, {"data.list_insert", IF_LIST_INSERT}, {"data.list_index_of", IF_LIST_INDEX_OF},
        {"data.list_join", IF_LIST_JOIN}, {"data.list_sum", IF_LIST_SUM}, {"data.list_random", IF_LIST_RANDOM},
        {"data.list_shuffle", IF_LIST_SHUFFLE}, {"data.list_sort", IF_LIST_SORT}, {"data.list_from_text", IF_LIST_FROM_TEXT},
        {"data.var_exists", IF_VAR_EXISTS}, {"data.delete_var", IF_DELETE_VAR},
        {"data.persist_has", IF_PERSIST_HAS}, {"data.persist_delete", IF_PERSIST_DELETE},
    };
    auto it = table.find(kind);
    return it == table.end() ? static_cast<int16_t>(IF_HOST) : it->second;
}

constexpr size_t kMaxTextLen = 512;

std::string capText(std::string s) {
    if (s.size() > kMaxTextLen) s.resize(kMaxTextLen);
    return s;
}

// Splits UTF-8 text into code points so substring/reverse never cut a character in half.
std::vector<std::string> utf8Chars(std::string const& s) {
    std::vector<std::string> out;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = (c < 0x80) ? 1 : ((c >> 5) == 0x6) ? 2 : ((c >> 4) == 0xE) ? 3 : ((c >> 3) == 0x1E) ? 4 : 1;
        if (i + len > s.size()) len = 1;
        out.emplace_back(s.substr(i, len));
        i += len;
    }
    return out;
}

struct Rgb { int r = 255, g = 255, b = 255; };

Rgb parseHexRgb(std::string const& hex) {
    std::string h = hex;
    if (!h.empty() && h[0] == '#') h.erase(h.begin());
    Rgb c;
    if (h.size() < 6) return c;
    auto byte = [&](size_t off) {
        int v = 0;
        for (size_t i = 0; i < 2; ++i) {
            char ch = h[off + i];
            v <<= 4;
            if (ch >= '0' && ch <= '9') v |= ch - '0';
            else if (ch >= 'a' && ch <= 'f') v |= ch - 'a' + 10;
            else if (ch >= 'A' && ch <= 'F') v |= ch - 'A' + 10;
            else return 255;
        }
        return v;
    };
    c.r = byte(0); c.g = byte(2); c.b = byte(4);
    return c;
}

std::string toHexRgb(double r, double g, double b) {
    auto cl = [](double v) { return static_cast<int>(std::clamp(std::round(std::isfinite(v) ? v : 0.0), 0.0, 255.0)); };
    char buf[8];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", cl(r), cl(g), cl(b));
    return buf;
}

std::string hsvHex(double h, double s, double v) {
    h = std::fmod(std::isfinite(h) ? h : 0.0, 360.0);
    if (h < 0) h += 360.0;
    s = std::clamp(std::isfinite(s) ? s : 0.0, 0.0, 1.0);
    v = std::clamp(std::isfinite(v) ? v : 0.0, 0.0, 1.0);
    double c = v * s;
    double x = c * (1.0 - std::fabs(std::fmod(h / 60.0, 2.0) - 1.0));
    double m = v - c;
    double r = 0, g = 0, b = 0;
    if (h < 60) { r = c; g = x; } else if (h < 120) { r = x; g = c; }
    else if (h < 180) { g = c; b = x; } else if (h < 240) { g = x; b = c; }
    else if (h < 300) { r = x; b = c; } else { r = c; b = x; }
    return toHexRgb((r + m) * 255.0, (g + m) * 255.0, (b + m) * 255.0);
}

std::string fixedNumber(double v, int decimals) {
    if (!std::isfinite(v)) v = 0.0;
    decimals = std::clamp(decimals, 0, 6);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", decimals, v);
    return buf;
}

} // namespace

std::vector<PaiValue>* PaiVMInstance::listFor(std::string const& name, bool create) {
    if (name.empty()) return nullptr;
    auto it = m_lists.find(name);
    if (it != m_lists.end()) return &it->second;
    if (!create || m_lists.size() >= 32) return nullptr;
    return &m_lists[name];
}

bool PaiVMInstance::callGeneric(Fiber& f, int32_t kindIdx, IKernelHost& host) {
    if (kindIdx < 0 || static_cast<size_t>(kindIdx) >= m_program.strPool.size()) return true;
    auto const& kind = m_program.strPool[static_cast<size_t>(kindIdx)];
    auto const* def = findBlockDef(kind);
    if (!def) {
        m_stepFault = "Unknown block at runtime: " + kind;
        return false;
    }
    size_t argc = def->params.size();
    std::vector<PaiValue> args(argc);
    for (size_t i = argc; i-- > 0;) args[i] = pop(f);

    if (static_cast<size_t>(kindIdx) >= m_internalFn.size()) m_internalFn.resize(m_program.strPool.size(), -2);
    int16_t& fn = m_internalFn[static_cast<size_t>(kindIdx)];
    if (fn == -2) fn = internalFnFor(kind);

    bool const isExpr = isExpressionShape(def->shape);
    PaiValue out;
    if (fn >= 0) {
        bool cont = evalInternal(fn, args, f, out);
        if (isExpr) push(f, std::move(out));
        return cont;
    }
    if (isExpr) {
        push(f, host.onGenericQuery(m_program.manifest.id, kind, args));
    } else {
        host.onGenericCall(m_program.manifest.id, kind, args);
    }
    return true;
}

bool PaiVMInstance::evalInternal(int fnId, std::vector<PaiValue>& a, Fiber& f, PaiValue& out) {
    auto num = [&](size_t i) { return i < a.size() ? a[i].asNum() : 0.0; };
    auto str = [&](size_t i) { return i < a.size() ? a[i].asStr() : std::string(); };
    auto bln = [&](size_t i) { return i < a.size() && a[i].asBool(); };

    switch (fnId) {
        case IF_EVENT_TEXT: out = PaiValue::fromStr(f.evtText); break;
        case IF_EVENT_NUMBER: out = PaiValue::fromNum(f.evtNum); break;
        case IF_DELTA_TIME: out = PaiValue::fromNum(static_cast<double>(m_lastDt)); break;
        case IF_CLOCK: {
            std::time_t now = std::time(nullptr);
            std::tm tmv{};
            if (auto* p = std::localtime(&now)) tmv = *p;
            auto unit = str(0);
            double v = 0.0;
            if (unit == "minute") v = tmv.tm_min;
            else if (unit == "second") v = tmv.tm_sec;
            else if (unit == "weekday") v = tmv.tm_wday;
            else if (unit == "day") v = tmv.tm_mday;
            else if (unit == "month") v = tmv.tm_mon + 1;
            else if (unit == "year") v = tmv.tm_year + 1900;
            else if (unit == "unix") v = static_cast<double>(now);
            else v = tmv.tm_hour;
            out = PaiValue::fromNum(v);
            break;
        }
        case IF_XOR: out = PaiValue::fromBool(bln(0) != bln(1)); break;
        case IF_BETWEEN: {
            double x = num(0), lo = num(1), hi = num(2);
            if (lo > hi) std::swap(lo, hi);
            out = PaiValue::fromBool(x >= lo && x <= hi);
            break;
        }
        case IF_TERNARY: out = bln(0) ? (a.size() > 1 ? a[1] : PaiValue::nil()) : (a.size() > 2 ? a[2] : PaiValue::nil()); break;
        case IF_CHANCE: out = PaiValue::fromBool(nextRandom01() * 100.0 < std::clamp(num(0), 0.0, 100.0)); break;
        case IF_IS_EMPTY: out = PaiValue::fromBool(str(0).empty()); break;
        case IF_BOOL: out = PaiValue::fromBool(bln(0)); break;

        case IF_NUMBER: out = PaiValue::fromNum(num(0)); break;
        case IF_RANDOM_INT: {
            double lo = std::floor(num(0)), hi = std::floor(num(1));
            if (lo > hi) std::swap(lo, hi);
            double span = std::min(hi - lo + 1.0, 1e9);
            out = PaiValue::fromNum(lo + std::min(span - 1.0, std::floor(nextRandom01() * span)));
            break;
        }
        case IF_ATAN2: out = PaiValue::fromNum(std::atan2(num(0), num(1)) * 57.29577951308232); break;
        case IF_ROUND_TO: {
            double p = std::pow(10.0, std::clamp(std::round(num(1)), 0.0, 6.0));
            out = PaiValue::fromNum(std::round(num(0) * p) / p);
            break;
        }
        case IF_FUNC: {
            auto fn = str(0);
            double x = num(1), r = 0.0;
            if (fn == "ceil") r = std::ceil(x);
            else if (fn == "sign") r = (x > 0) - (x < 0);
            else if (fn == "exp") r = std::exp(std::clamp(x, -50.0, 50.0));
            else if (fn == "ln") r = x > 0 ? std::log(x) : 0.0;
            else if (fn == "log10") r = x > 0 ? std::log10(x) : 0.0;
            else if (fn == "tan") r = std::tan(x * 0.017453292519943295);
            else if (fn == "int") r = std::trunc(x);
            else if (fn == "frac") r = x - std::trunc(x);
            else if (fn == "neg") r = -x;
            out = PaiValue::fromNum(std::isfinite(r) ? r : 0.0);
            break;
        }
        case IF_WAVE: {
            auto shape = str(0);
            double period = std::max(0.01, num(1));
            double t = std::fmod(m_uptimeSec / period, 1.0);
            double w = 0.0;
            if (shape == "triangle") w = 1.0 - 4.0 * std::fabs(t - 0.5);
            else if (shape == "square") w = t < 0.5 ? 1.0 : -1.0;
            else if (shape == "saw") w = 2.0 * t - 1.0;
            else w = std::sin(t * 6.283185307179586);
            out = PaiValue::fromNum(num(3) + w * num(2));
            break;
        }
        case IF_SMOOTHSTEP: {
            double e0 = num(0), e1 = num(1), x = num(2);
            double t = std::fabs(e1 - e0) < 1e-9 ? (x >= e1 ? 1.0 : 0.0) : std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
            out = PaiValue::fromNum(t * t * (3.0 - 2.0 * t));
            break;
        }
        case IF_PING_PONG: {
            double len = std::max(1e-6, std::fabs(num(1)));
            double t = std::fmod(std::fabs(num(0)), len * 2.0);
            out = PaiValue::fromNum(t > len ? len * 2.0 - t : t);
            break;
        }
        case IF_ANGLE_TO: out = PaiValue::fromNum(std::atan2(num(3) - num(1), num(2) - num(0)) * 57.29577951308232); break;
        case IF_PERCENT: out = PaiValue::fromNum(std::fabs(num(1)) < 1e-9 ? 0.0 : num(0) / num(1) * 100.0); break;
        case IF_SNAP: {
            double step = num(1);
            out = PaiValue::fromNum(std::fabs(step) < 1e-9 ? num(0) : std::round(num(0) / step) * step);
            break;
        }
        case IF_PI: out = PaiValue::fromNum(3.141592653589793); break;

        case IF_SUBSTRING: {
            auto chars = utf8Chars(str(0));
            long long start = std::max(0LL, static_cast<long long>(num(1)));
            long long len = std::max(0LL, static_cast<long long>(num(2)));
            std::string r;
            for (long long i = start; i < static_cast<long long>(chars.size()) && i < start + len; ++i) r += chars[static_cast<size_t>(i)];
            out = PaiValue::fromStr(capText(std::move(r)));
            break;
        }
        case IF_STARTS_WITH: { auto t = str(0), p = str(1); out = PaiValue::fromBool(t.rfind(p, 0) == 0); break; }
        case IF_ENDS_WITH: {
            auto t = str(0), sfx = str(1);
            out = PaiValue::fromBool(sfx.size() <= t.size() && t.compare(t.size() - sfx.size(), sfx.size(), sfx) == 0);
            break;
        }
        case IF_TRIM: {
            auto t = str(0);
            size_t b = t.find_first_not_of(" \t\r\n");
            size_t e = t.find_last_not_of(" \t\r\n");
            out = PaiValue::fromStr(b == std::string::npos ? std::string() : t.substr(b, e - b + 1));
            break;
        }
        case IF_REPEAT: {
            auto t = str(0);
            int n = static_cast<int>(std::clamp(num(1), 0.0, 512.0));
            std::string r;
            for (int i = 0; i < n && !t.empty() && r.size() + t.size() <= kMaxTextLen; ++i) r += t;
            out = PaiValue::fromStr(std::move(r));
            break;
        }
        case IF_REVERSE: {
            auto chars = utf8Chars(str(0));
            std::string r;
            for (auto it = chars.rbegin(); it != chars.rend(); ++it) r += *it;
            out = PaiValue::fromStr(capText(std::move(r)));
            break;
        }
        case IF_INDEX_OF: {
            auto t = str(0), n = str(1);
            auto pos = n.empty() ? std::string::npos : t.find(n);
            out = PaiValue::fromNum(pos == std::string::npos ? -1.0 : static_cast<double>(pos));
            break;
        }
        case IF_TO_NUMBER: out = PaiValue::fromNum(PaiValue::fromStr(str(0)).asNum()); break;
        case IF_FORMAT_NUMBER: out = PaiValue::fromStr(fixedNumber(num(0), static_cast<int>(num(1)))); break;
        case IF_CHAR_AT: {
            auto chars = utf8Chars(str(0));
            long long i = static_cast<long long>(num(1));
            out = PaiValue::fromStr((i >= 0 && i < static_cast<long long>(chars.size())) ? chars[static_cast<size_t>(i)] : std::string());
            break;
        }
        case IF_COUNT: {
            auto t = str(0), n = str(1);
            int c = 0;
            if (!n.empty()) {
                for (size_t pos = t.find(n); pos != std::string::npos && c < 10000; pos = t.find(n, pos + n.size())) ++c;
            }
            out = PaiValue::fromNum(c);
            break;
        }
        case IF_JOIN3: out = PaiValue::fromStr(capText(str(0) + str(1) + str(2))); break;
        case IF_NEWLINE: out = PaiValue::fromStr("\n"); break;

        case IF_RGB: out = PaiValue::fromStr(toHexRgb(num(0), num(1), num(2))); break;
        case IF_HSV: out = PaiValue::fromStr(hsvHex(num(0), num(1), num(2))); break;
        case IF_MIX: {
            auto ca = parseHexRgb(str(0)), cb = parseHexRgb(str(1));
            double t = std::clamp(num(2), 0.0, 1.0);
            out = PaiValue::fromStr(toHexRgb(ca.r + (cb.r - ca.r) * t, ca.g + (cb.g - ca.g) * t, ca.b + (cb.b - ca.b) * t));
            break;
        }
        case IF_RANDOM_COLOR: out = PaiValue::fromStr(hsvHex(nextRandom01() * 360.0, 0.75, 1.0)); break;
        case IF_RAINBOW: {
            double h = std::fmod(m_uptimeSec * 0.25 * num(0) + num(1), 1.0);
            out = PaiValue::fromStr(hsvHex(h * 360.0, 0.85, 1.0));
            break;
        }
        case IF_BRIGHTNESS: {
            auto c = parseHexRgb(str(0));
            double k = std::clamp(num(1), 0.0, 4.0);
            out = PaiValue::fromStr(toHexRgb(c.r * k, c.g * k, c.b * k));
            break;
        }
        case IF_CHANNEL: {
            auto c = parseHexRgb(str(0));
            auto ch = str(1);
            out = PaiValue::fromNum(ch == "g" ? c.g : (ch == "b" ? c.b : c.r));
            break;
        }
        case IF_INVERT: {
            auto c = parseHexRgb(str(0));
            out = PaiValue::fromStr(toHexRgb(255 - c.r, 255 - c.g, 255 - c.b));
            break;
        }

        case IF_LIST_SET: {
            if (auto* l = listFor(str(0), false)) {
                long long i = static_cast<long long>(num(1));
                if (i >= 0 && i < static_cast<long long>(l->size()) && a.size() > 2) (*l)[static_cast<size_t>(i)] = a[2];
            }
            break;
        }
        case IF_LIST_INSERT: {
            if (auto* l = listFor(str(0), true); l && l->size() < kMaxListItems && a.size() > 2) {
                long long i = std::clamp(static_cast<long long>(num(1)), 0LL, static_cast<long long>(l->size()));
                l->insert(l->begin() + i, a[2]);
            }
            break;
        }
        case IF_LIST_INDEX_OF: {
            double idx = -1.0;
            if (auto* l = listFor(str(0), false); l && a.size() > 1) {
                for (size_t i = 0; i < l->size(); ++i) {
                    if ((*l)[i].equals(a[1])) { idx = static_cast<double>(i); break; }
                }
            }
            out = PaiValue::fromNum(idx);
            break;
        }
        case IF_LIST_JOIN: {
            std::string r;
            if (auto* l = listFor(str(0), false)) {
                auto sep = str(1);
                for (size_t i = 0; i < l->size() && r.size() < kMaxTextLen; ++i) {
                    if (i) r += sep;
                    r += (*l)[i].asStr();
                }
            }
            out = PaiValue::fromStr(capText(std::move(r)));
            break;
        }
        case IF_LIST_SUM: {
            double sum = 0.0;
            if (auto* l = listFor(str(0), false)) for (auto const& v : *l) sum += v.asNum();
            out = PaiValue::fromNum(sum);
            break;
        }
        case IF_LIST_RANDOM: {
            auto* l = listFor(str(0), false);
            if (l && !l->empty()) {
                size_t i = std::min(l->size() - 1, static_cast<size_t>(nextRandom01() * static_cast<double>(l->size())));
                out = (*l)[i];
            }
            break;
        }
        case IF_LIST_SHUFFLE: {
            if (auto* l = listFor(str(0), false)) {
                for (size_t i = l->size(); i > 1; --i) {
                    size_t j = std::min(i - 1, static_cast<size_t>(nextRandom01() * static_cast<double>(i)));
                    std::swap((*l)[i - 1], (*l)[j]);
                }
            }
            break;
        }
        case IF_LIST_SORT: {
            if (auto* l = listFor(str(0), false)) {
                bool desc = str(1) == "desc";
                bool numeric = std::all_of(l->begin(), l->end(), [](PaiValue const& v) {
                    return v.type == PaiValue::Type::Number || v.type == PaiValue::Type::Bool;
                });
                std::stable_sort(l->begin(), l->end(), [&](PaiValue const& x, PaiValue const& y) {
                    bool lt = numeric ? x.asNum() < y.asNum() : x.asStr() < y.asStr();
                    bool gt = numeric ? x.asNum() > y.asNum() : x.asStr() > y.asStr();
                    return desc ? gt : lt;
                });
            }
            break;
        }
        case IF_LIST_FROM_TEXT: {
            if (auto* l = listFor(str(0), true)) {
                l->clear();
                auto t = str(1), sep = str(2);
                if (sep.empty()) {
                    for (auto& ch : utf8Chars(t)) {
                        if (l->size() >= kMaxListItems) break;
                        l->push_back(PaiValue::fromStr(ch));
                    }
                } else {
                    size_t pos = 0;
                    while (l->size() < kMaxListItems) {
                        size_t next = t.find(sep, pos);
                        l->push_back(PaiValue::fromStr(t.substr(pos, next == std::string::npos ? std::string::npos : next - pos)));
                        if (next == std::string::npos) break;
                        pos = next + sep.size();
                    }
                }
            }
            break;
        }
        case IF_VAR_EXISTS: out = PaiValue::fromBool(m_vars.count(str(0)) > 0); break;
        case IF_DELETE_VAR: m_vars.erase(str(0)); break;
        case IF_PERSIST_HAS: out = PaiValue::fromBool(m_persist.count(str(0)) > 0); break;
        case IF_PERSIST_DELETE: {
            auto key = str(0);
            if (auto it = m_persist.find(key); it != m_persist.end()) {
                m_persistBytes -= std::min(m_persistBytes, it->first.size() + it->second.size());
                m_persist.erase(it);
                m_persistDirty = true;
            }
            break;
        }
        default: break;
    }
    return true;
}

} // namespace paimon::mods
