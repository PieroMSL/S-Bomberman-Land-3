// Ahead-of-time translated VU1 microprograms.
//
// A translation is generated from one 16 KiB VU1 code image (BL3_VU_AOT_GEN=<dir>, see
// VU1Interpreter::writeAotTranslation) and compiled into ps2_vu1_aot.cpp. Every instruction pair becomes
// a call to Vu1Aot::step with the decoded pair as a compile-time constant, so the scoreboard, branch and
// halt logic of the interpreter loop fold to the few statements that pair needs, and the common upper
// and lower operations run as specialized inline code. Anything not specialized calls the interpreter's
// execUpper/execLower, and step() is a copy of the interpreter loop body (VU1Interpreter::run), so the
// observable behaviour and the cycle accounting are the interpreter's.
#pragma once

#include "runtime/ps2_vu1.h"
#include "ps2_vu1_detail.h"

#include <bit>
#include <cmath>
#include <cstring>
#include <immintrin.h>
#include <limits>

#if defined(_MSC_VER)
#define BL3_VU_AOT_INLINE __forceinline
#else
#define BL3_VU_AOT_INLINE inline __attribute__((always_inline))
#endif

using Vu1AotRunner = void (*)(VU1Interpreter &vu, uint8_t *vuData, uint32_t dataSize, GS &gs, PS2Memory *memory,
                              uint64_t budgetEnd, bool &programEnded, uint64_t &executedPairs);

// Returns the translation of the VU1 code image with this FNV-1a hash, or nullptr (ps2_vu1_aot.cpp).
Vu1AotRunner vu1AotLookup(uint64_t imageHash);

struct Vu1Aot
{
    using V = VU1Interpreter;
    using Pair = V::DecodedInstructionPair;
    using Usage = V::InstructionUsage;
    using Access = V::VfAccess;
    static constexpr V::Pipeline PNone = V::PipelineNone;
    static constexpr V::Pipeline PFmac = V::PipelineFmac;
    static constexpr V::Pipeline PLsu = V::PipelineLsu;
    static constexpr V::Pipeline PFdiv = V::PipelineFdiv;
    static constexpr V::Pipeline PEfu = V::PipelineEfu;
    static constexpr V::Pipeline PIalu = V::PipelineIalu;
    static constexpr V::Pipeline PBranch = V::PipelineBranch;
    static constexpr V::Pipeline PXgkick = V::PipelineXgkick;

    static constexpr uint8_t lane(uint32_t component) { return static_cast<uint8_t>(1u << (3u - component)); }

    // VU1Interpreter::advanceOneCycle with the commit/XGKICK early-outs inline.
    static BL3_VU_AOT_INLINE void tick(V &vu)
    {
        ++vu.m_cycle;
        vu.m_state.cycles = vu.m_cycle;
        if (vu.m_cycle >= vu.m_nextCommitCycle)
            vu.commitReadyPipelines();
        if (vu.m_xgkick.active)
            vu.progressXgkick();
    }

    // VU1Interpreter::calculatePairReadyCycle.
    static BL3_VU_AOT_INLINE uint64_t readyCycle(const V &vu, const Pair &d)
    {
        uint64_t ready = vu.m_cycle;
        const uint64_t *vfReady = vu.m_vfReady[0].data();
        for (uint32_t index = 0; index < d.vfReadCount; ++index)
            ready = std::max(ready, vfReady[d.vfReadIdx[index]]);
        for (uint32_t pending = d.viReadMask; pending != 0u; pending &= pending - 1u)
            ready = std::max(ready, vu.m_viReady[static_cast<uint32_t>(std::countr_zero(pending))]);
        for (uint32_t component = 0; component < 4u; ++component)
            if ((d.accReadLanes & lane(component)) != 0u)
                ready = std::max(ready, vu.m_accReady[component]);
        if (d.lowerUsage.pipeline == V::PipelineFdiv && vu.m_fdiv.valid)
            ready = std::max(ready, vu.m_fdiv.readyCycle);
        if (d.lowerUsage.pipeline == V::PipelineEfu)
            ready = std::max(ready, vu.m_efuResourceReady);
        if (d.lowerUsage.waitQ && vu.m_fdiv.valid)
            ready = std::max(ready, vu.m_fdiv.readyCycle);
        if (d.lowerUsage.waitP)
        {
            for (const auto &entry : vu.m_efu)
                if (entry.valid)
                    ready = std::max(ready, entry.readyCycle);
        }
        if (d.lowerUsage.pipeline == V::PipelineXgkick && vu.m_xgkick.active)
            ready = std::max(ready, vu.m_cycle + 1u);
        return ready;
    }

    // VU1Interpreter::markPairWrites.
    static BL3_VU_AOT_INLINE void markWrites(V &vu, const Pair &d)
    {
        uint64_t *vfReady = vu.m_vfReady[0].data();
        for (uint32_t index = 0; index < d.vfWriteCount; ++index)
            vfReady[d.vfWriteIdx[index]] = vu.m_cycle + d.vfWriteLat[index];
        for (uint32_t pending = d.viWriteMask; pending != 0u; pending &= pending - 1u)
            vu.m_viReady[static_cast<uint32_t>(std::countr_zero(pending))] = vu.m_cycle + d.viWriteLat;
        for (uint32_t component = 0; component < 4u; ++component)
            if ((d.accWriteLanes & lane(component)) != 0u)
                vu.m_accReady[component] = vu.m_cycle + V::kAccForwardLatency;
    }

    // The stall loop of VU1Interpreter::run (out of line: taken only when a source is not ready yet).
#if defined(_MSC_VER)
    __declspec(noinline)
#else
    __attribute__((noinline))
#endif
    static void stall(V &vu, const Pair &d, uint64_t ready, uint64_t budgetEnd)
    {
        while (ready > vu.m_cycle)
        {
            if (ready >= budgetEnd)
            {
                vu.advanceTo(budgetEnd);
                break;
            }
            vu.advanceTo(ready);
            ready = readyCycle(vu, d);
        }
    }

    // One instruction pair at m_state.pc == Pc: the body of the VU1Interpreter::run loop after the decode
    // (BL3_VU_EXACT_PIPE disables translations, so only its in-place VF/ACC write branch is kept).
    // Returns false when the run must stop (cycle budget reached or program ended).
    template <uint32_t Pc, class U, class L>
    static BL3_VU_AOT_INLINE bool step(V &vu, const Pair &d, uint64_t budgetEnd, U &&upper, L &&lower,
                                       bool &programEnded)
    {
        uint64_t ready = readyCycle(vu, d);
        while (ready > vu.m_cycle)
        {
            if (ready >= budgetEnd)
            {
                vu.advanceTo(budgetEnd);
                break;
            }
            vu.advanceTo(ready);
            ready = readyCycle(vu, d);
        }
        if (vu.m_cycle >= budgetEnd)
            return false;

        uint8_t writtenVi = 0u;
        int32_t oldVi = 0;
        if (d.viWriteMask != 0u)
        {
            writtenVi = static_cast<uint8_t>(std::countr_zero(static_cast<uint32_t>(d.viWriteMask)));
            oldVi = vu.m_state.vi[writtenVi];
        }

        vu.m_execPc = Pc;
        if (d.iBit)
        {
            upper();
            float immediate = 0.0f;
            std::memcpy(&immediate, &d.lower, sizeof(immediate));
            vu.m_state.i = vu.normalizeOperand(immediate);
        }
        else if (d.upperVfShadowReg != 0u)
        {
            float oldVf[4]{};
            float upperVf[4]{};
            std::memcpy(oldVf, vu.m_state.vf[d.upperVfShadowReg], sizeof(oldVf));
            upper();
            std::memcpy(upperVf, vu.m_state.vf[d.upperVfShadowReg], sizeof(upperVf));
            std::memcpy(vu.m_state.vf[d.upperVfShadowReg], oldVf, sizeof(oldVf));
            lower();
            std::memcpy(vu.m_state.vf[d.upperVfShadowReg], upperVf, sizeof(upperVf));
        }
        else
        {
            upper();
            lower();
        }

        vu.m_viBranchBackupValid = false;

        if (writtenVi != 0u)
        {
            const int32_t newVi = vu.m_state.vi[writtenVi];
            vu.m_state.vi[writtenVi] = oldVi;
            const uint32_t latency = d.lowerUsage.viLatency != 0u ? d.lowerUsage.viLatency : d.lowerUsage.latency;
            vu.queueViWrite(writtenVi, newVi, latency);
        }

        markWrites(vu, d);
        if (writtenVi != 0u && d.lowerUsage.delaysNextBranchRead)
            vu.recordViWriteForBranch(writtenVi, oldVi);

        vu.m_state.vf[0][0] = 0.0f;
        vu.m_state.vf[0][1] = 0.0f;
        vu.m_state.vf[0][2] = 0.0f;
        vu.m_state.vf[0][3] = 1.0f;
        vu.m_state.vi[0] = 0;

        // VU1 code memory is 16 KiB (translations are only made for that size).
        vu.m_state.pc = (Pc + 8u) & 0x3FF8u;
        if (vu.m_state.branchPending)
        {
            if (vu.m_state.branchDelay == 0u)
            {
                vu.m_state.pc = vu.m_state.branchTarget & vu.microAddressMask();
                vu.m_state.branchPending = false;
            }
            else
            {
                --vu.m_state.branchDelay;
            }
        }

        const bool dHalt = d.dBit && vu.m_state.dBitEnabled;
        const bool tHalt = d.tBit && vu.m_state.tBitEnabled;
        const bool haltBit = dHalt || tHalt;
        const bool haltBranch = haltBit && d.lowerUsage.pipeline == V::PipelineBranch;

        if (vu.m_state.haltAfterDelaySlot)
        {
            vu.m_state.stoppedByD = vu.m_pendingHaltD;
            vu.m_state.stoppedByT = vu.m_pendingHaltT;
            programEnded = true;
        }
        else if (vu.m_state.ebit)
            programEnded = true;
        else if (haltBit && !haltBranch)
        {
            vu.m_state.stoppedByD = dHalt;
            vu.m_state.stoppedByT = tHalt;
            programEnded = true;
        }
        else if (d.eBit)
            vu.m_state.ebit = true;
        else if (haltBranch)
        {
            vu.m_state.haltAfterDelaySlot = true;
            vu.m_pendingHaltD = dHalt;
            vu.m_pendingHaltT = tHalt;
        }

        tick(vu);
        return !programEnded && !vu.m_stopRequested;
    }

    // ---------------------------------------------------------------- upper

    static BL3_VU_AOT_INLINE __m128 normalize4(__m128 value)
    {
        const __m128i bits = _mm_castps_si128(value);
        const __m128i expMask = _mm_set1_epi32(0x7F800000);
        const __m128i sign = _mm_and_si128(bits, _mm_set1_epi32(static_cast<int>(0x80000000u)));
        const __m128i exponent = _mm_and_si128(bits, expMask);
        __m128i out = _mm_blendv_epi8(bits, sign, _mm_cmpeq_epi32(exponent, _mm_setzero_si128()));
        out = _mm_blendv_epi8(out, _mm_or_si128(sign, _mm_set1_epi32(0x7F7FFFFF)), _mm_cmpeq_epi32(exponent, expMask));
        return _mm_castsi128_ps(out);
    }

    static BL3_VU_AOT_INLINE uint32_t normalLanes(__m128 value)
    {
        const __m128i exponent = _mm_and_si128(_mm_castps_si128(value), _mm_set1_epi32(0x7F800000));
        const __m128i bad = _mm_or_si128(_mm_cmpeq_epi32(exponent, _mm_setzero_si128()),
                                         _mm_cmpeq_epi32(exponent, _mm_set1_epi32(0x7F800000)));
        const uint32_t good = ~static_cast<uint32_t>(_mm_movemask_ps(_mm_castsi128_ps(bad))) & 0xFu;
        return ((good & 1u) << 3) | ((good & 2u) << 1) | ((good & 4u) >> 1) | ((good & 8u) >> 3);
    }

    // KOpMul is OPMULA (ACC = vs.yzx * vt.zxy, w = 0) and KOpMsub is OPMSUB (fd = ACC - vs.yzx * vt.zxy).
    enum Kind : uint8_t { KAdd, KSub, KMul, KMadd, KMsub, KOpMul, KOpMsub };
    enum Source : uint8_t { SBc, SQ, SI, SVt };

    // VU1Interpreter::updateFmacFlags with a constant dest.
    template <uint8_t Dest>
    static BL3_VU_AOT_INLINE void pushFmacFlags(V &vu, const uint8_t *laneFlags, uint32_t sticky)
    {
        if constexpr (Dest == 0u)
            return;
        else
        {
            uint32_t mac = 0u;
            uint32_t status = 0u;
            for (uint32_t component = 0; component < 4u; ++component)
            {
                const uint32_t laneBit = lane(component);
                if ((Dest & laneBit) == 0u)
                    continue;
                const uint32_t flags = laneFlags[component];
                mac |= ((flags & 0x1u) != 0u ? laneBit : 0u) | ((flags & 0x2u) != 0u ? laneBit << 4 : 0u) |
                       ((flags & 0x4u) != 0u ? laneBit << 8 : 0u) | ((flags & 0x8u) != 0u ? laneBit << 12 : 0u);
                status |= flags;
            }
            V::FlagPipelineEntry *entry = vu.pushFlagEntry();
            if (!entry)
            {
                vu.reportReservedInstruction(true, 0xFFFFFFFFu);
                return;
            }
            entry->mac = mac;
            entry->status = status;
            entry->extraSticky = sticky;
            entry->writesMac = true;
            entry->writesStatus = true;
        }
    }

    static BL3_VU_AOT_INLINE bool negativeDouble(double value)
    {
        uint64_t bits;
        std::memcpy(&bits, &value, sizeof(bits));
        return (bits >> 63) != 0u;
    }

    // One lane of fmac's flag/exact-result pass (see fmac). Returns false when the interpreter must run the
    // instruction (a FLT_MAX host result).
    template <uint32_t W, Kind K, bool FlagsDead, uint32_t Component>
    static BL3_VU_AOT_INLINE bool fmacLane(float *r, const float *a, const float *b, const float *c, uint32_t normal,
                                           uint8_t *laneFlags, uint32_t &sticky)
    {
        constexpr uint8_t dest = static_cast<uint8_t>((W >> 21) & 0xFu);
        constexpr uint32_t laneBit = lane(Component);
        constexpr bool cross = K == KOpMul || K == KOpMsub;
        constexpr bool productSum = K == KMadd || K == KMsub || K == KOpMsub;
        if constexpr ((dest & laneBit) == 0u)
            return true;
        else
        {
            uint32_t bits = 0u;
            std::memcpy(&bits, &r[Component], sizeof(bits));
            if ((bits & 0x7FFFFFFFu) == 0x7F7FFFFFu)
                return false;
            // With the flags unread the interpreter keeps every normal host lane (applyFmacResultWithoutFlags).
            if (FlagsDead && (normal & laneBit) != 0u)
                return true;
            if constexpr (!productSum)
            {
                if ((normal & laneBit) != 0u)
                {
                    laneFlags[Component] = (bits & 0x80000000u) != 0u ? 0x2u : 0u;
                    return true;
                }
            }
            constexpr double kMax = static_cast<double>(std::numeric_limits<float>::max());
            constexpr double kMin = static_cast<double>(std::numeric_limits<float>::min());
            const double product = static_cast<double>(a[Component]) * static_cast<double>(b[Component]);
            double exact;
            if constexpr (cross && Component == 3u)
                exact = 0.0;
            else if constexpr (K == KAdd)
                exact = static_cast<double>(a[Component]) + static_cast<double>(b[Component]);
            else if constexpr (K == KSub)
                exact = static_cast<double>(a[Component]) - static_cast<double>(b[Component]);
            else if constexpr (K == KMul || K == KOpMul)
                exact = product;
            else if constexpr (K == KMadd)
                exact = static_cast<double>(c[Component]) + product;
            else
                exact = static_cast<double>(c[Component]) - product;
            // normalizeFmacExactResult.
            const bool negative = negativeDouble(exact);
            const double magnitude = std::fabs(exact);
            uint8_t flags = negative ? 0x2u : 0u;
            const uint32_t signBits = negative ? 0x80000000u : 0u;
            if (magnitude == 0.0)
            {
                flags |= 0x1u;
                std::memcpy(&r[Component], &signBits, 4);
            }
            else if (magnitude > kMax)
            {
                flags |= 0x8u;
                const uint32_t maxBits = signBits | 0x7F7FFFFFu;
                std::memcpy(&r[Component], &maxBits, 4);
            }
            else if (magnitude < kMin)
            {
                flags |= 0x5u;
                std::memcpy(&r[Component], &signBits, 4);
            }
            laneFlags[Component] = flags;
            if constexpr (productSum && !FlagsDead)
            {
                // calculateFmacProductSticky: the product's own Z/S/U/O conditions.
                const double productMagnitude = std::fabs(product);
                uint32_t productFlags = negativeDouble(product) ? 0x2u : 0u;
                if (productMagnitude == 0.0)
                    productFlags |= 0x1u;
                else if (productMagnitude > kMax)
                    productFlags |= 0x8u;
                else if (productMagnitude < kMin)
                    productFlags |= 0x5u;
                sticky |= productFlags;
            }
            return true;
        }
    }

    // VU1Interpreter::execUpper + applyFmacDest/applyFmacDestAcc with every field constant. The vector result
    // is the host float result, as in the interpreter; a lane that is not a normal float is rewritten from
    // the double-precision exact result the way normalizeFmacExactResult does (zero, overflow, underflow),
    // and the flags are those of calculateFmacExactResult/calculateFmacProductSticky.
    template <uint32_t W, Kind K, Source S, bool ToAcc, bool FlagsDead>
    static BL3_VU_AOT_INLINE void fmac(V &vu)
    {
        constexpr uint8_t dest = static_cast<uint8_t>((W >> 21) & 0xFu);
        constexpr uint8_t fs = static_cast<uint8_t>((W >> 11) & 0x1Fu);
        constexpr uint8_t ft = static_cast<uint8_t>((W >> 16) & 0x1Fu);
        constexpr uint8_t fd = static_cast<uint8_t>((W >> 6) & 0x1Fu);
        constexpr uint8_t op = static_cast<uint8_t>(W & 0x3Fu);
        constexpr uint8_t code = ToAcc ? static_cast<uint8_t>((W & 0x3u) | ((W >> 4) & 0x7Cu)) : op;
        constexpr bool cross = K == KOpMul || K == KOpMsub;
        constexpr bool productSum = K == KMadd || K == KMsub || K == KOpMsub;
        constexpr bool hasAcc = K == KMadd || K == KMsub || K == KOpMsub;

        __m128 vs = normalize4(_mm_loadu_ps(vu.m_state.vf[fs]));
        __m128 vt;
        if constexpr (S == SBc)
            vt = _mm_set1_ps(vu.normalizeOperand(vu.m_state.vf[ft][code & 3u]));
        else if constexpr (S == SQ)
            vt = _mm_set1_ps(vu.normalizeOperand(vu.m_state.q));
        else if constexpr (S == SI)
            vt = _mm_set1_ps(vu.normalizeOperand(vu.m_state.i));
        else
            vt = normalize4(_mm_loadu_ps(vu.m_state.vf[ft]));
        if constexpr (cross)
        {
            // memory order x,y,z,w: left = (y,z,x,w), right = (z,x,y,w).
            vs = _mm_shuffle_ps(vs, vs, _MM_SHUFFLE(3, 0, 2, 1));
            vt = _mm_shuffle_ps(vt, vt, _MM_SHUFFLE(3, 1, 0, 2));
        }
        __m128 acc{};
        if constexpr (hasAcc)
            acc = normalize4(_mm_loadu_ps(vu.m_state.acc));
        __m128 result;
        if constexpr (K == KAdd)
            result = _mm_add_ps(vs, vt);
        else if constexpr (K == KSub)
            result = _mm_sub_ps(vs, vt);
        else if constexpr (K == KMul || K == KOpMul)
            result = _mm_mul_ps(vs, vt);
        else if constexpr (K == KMadd)
            result = _mm_add_ps(acc, _mm_mul_ps(vs, vt));
        else
            result = _mm_sub_ps(acc, _mm_mul_ps(vs, vt));
        if constexpr (cross)
            result = _mm_blend_ps(result, _mm_setzero_ps(), 0x8); // w = 0.0f

        const uint32_t normal = normalLanes(result) & dest;
        alignas(16) float r[4];
        _mm_store_ps(r, result);
        if (!FlagsDead || normal != dest)
        {
            alignas(16) float a[4], b[4], c[4];
            _mm_store_ps(a, vs);
            _mm_store_ps(b, vt);
            if constexpr (hasAcc)
                _mm_store_ps(c, acc);
            uint8_t laneFlags[4]{};
            uint32_t sticky = 0u;
            const bool ok = fmacLane<W, K, FlagsDead, 0>(r, a, b, c, normal, laneFlags, sticky) &&
                            fmacLane<W, K, FlagsDead, 1>(r, a, b, c, normal, laneFlags, sticky) &&
                            fmacLane<W, K, FlagsDead, 2>(r, a, b, c, normal, laneFlags, sticky) &&
                            fmacLane<W, K, FlagsDead, 3>(r, a, b, c, normal, laneFlags, sticky);
            if (!ok)
            {
                vu.execUpper(W);
                return;
            }
            if constexpr (!FlagsDead)
            {
                vu.m_currentUpperInstruction = W;
                pushFmacFlags<dest>(vu, laneFlags, sticky);
            }
        }

        vu.m_currentUpperInstruction = W;
        float *target = ToAcc ? vu.m_state.acc : vu.m_state.vf[fd];
        if constexpr ((dest & 0x8u) != 0u)
            target[0] = r[0];
        if constexpr ((dest & 0x4u) != 0u)
            target[1] = r[1];
        if constexpr ((dest & 0x2u) != 0u)
            target[2] = r[2];
        if constexpr ((dest & 0x1u) != 0u)
            target[3] = r[3];
    }

    // MAXbc/MAXi/MAX and MINIbc/MINIi/MINI (VU1Interpreter::execUpper): (vs > t) ? vs : t on normalized
    // operands, which is what MAXPS/MINPS compute; no flags.
    enum MinMaxSource : uint8_t { MBc, MI, MVt };
    template <uint32_t W, bool Max, MinMaxSource S>
    static BL3_VU_AOT_INLINE void upperMinMax(V &vu)
    {
        constexpr uint8_t dest = static_cast<uint8_t>((W >> 21) & 0xFu);
        constexpr uint8_t fs = static_cast<uint8_t>((W >> 11) & 0x1Fu);
        constexpr uint8_t ft = static_cast<uint8_t>((W >> 16) & 0x1Fu);
        constexpr uint8_t fd = static_cast<uint8_t>((W >> 6) & 0x1Fu);
        vu.m_currentUpperInstruction = W;
        const __m128 vs = normalize4(_mm_loadu_ps(vu.m_state.vf[fs]));
        __m128 t;
        if constexpr (S == MBc)
            t = _mm_set1_ps(vu.normalizeOperand(vu.m_state.vf[ft][W & 3u]));
        else if constexpr (S == MI)
            t = _mm_set1_ps(vu.normalizeOperand(vu.m_state.i));
        else
            t = normalize4(_mm_loadu_ps(vu.m_state.vf[ft]));
        alignas(16) float lanes[4];
        _mm_store_ps(lanes, Max ? _mm_max_ps(vs, t) : _mm_min_ps(vs, t));
        applyDest<dest>(vu.m_state.vf[fd], lanes);
    }

    // ITOF0/4/12/15: the raw integer lanes of FS converted and scaled by a power of two (exact), into FT.
    template <uint32_t W, int Shift>
    static BL3_VU_AOT_INLINE void upperItof(V &vu)
    {
        constexpr uint8_t dest = static_cast<uint8_t>((W >> 21) & 0xFu);
        constexpr uint8_t fs = static_cast<uint8_t>((W >> 11) & 0x1Fu);
        constexpr uint8_t ft = static_cast<uint8_t>((W >> 16) & 0x1Fu);
        vu.m_currentUpperInstruction = W;
        __m128 r = _mm_cvtepi32_ps(_mm_loadu_si128(reinterpret_cast<const __m128i *>(vu.m_state.vf[fs])));
        if constexpr (Shift != 0)
            r = _mm_mul_ps(r, _mm_set1_ps(1.0f / static_cast<float>(1 << Shift)));
        alignas(16) float lanes[4];
        _mm_store_ps(lanes, r);
        applyDest<dest>(vu.m_state.vf[ft], lanes);
    }

    // FTOI0/4/12/15 (vuFloatToInt in ps2_vu1_upper.cpp).
    static BL3_VU_AOT_INLINE int32_t floatToInt(float value, float scale)
    {
        const double scaled = static_cast<double>(value) * static_cast<double>(scale);
        if (scaled >= static_cast<double>(std::numeric_limits<int32_t>::max()))
            return std::numeric_limits<int32_t>::max();
        if (scaled <= static_cast<double>(std::numeric_limits<int32_t>::min()))
            return std::numeric_limits<int32_t>::min();
        return static_cast<int32_t>(scaled);
    }

    template <uint32_t W, int Shift>
    static BL3_VU_AOT_INLINE void upperFtoi(V &vu)
    {
        constexpr uint8_t dest = static_cast<uint8_t>((W >> 21) & 0xFu);
        constexpr uint8_t fs = static_cast<uint8_t>((W >> 11) & 0x1Fu);
        constexpr uint8_t ft = static_cast<uint8_t>((W >> 16) & 0x1Fu);
        constexpr float scale = static_cast<float>(1 << Shift);
        vu.m_currentUpperInstruction = W;
        float lanes[4];
        for (uint32_t c = 0; c < 4u; ++c)
        {
            if ((dest & lane(c)) == 0u)
                continue;
            const int32_t iv = floatToInt(vu.normalizeOperand(vu.m_state.vf[fs][c]), scale);
            std::memcpy(&lanes[c], &iv, 4);
        }
        applyDest<dest>(vu.m_state.vf[ft], lanes);
    }

    // CLIP (VU1Interpreter::execUpper, upper special 0x1F).
    template <uint32_t W>
    static BL3_VU_AOT_INLINE void upperClip(V &vu)
    {
        constexpr uint8_t fs = static_cast<uint8_t>((W >> 11) & 0x1Fu);
        constexpr uint8_t ft = static_cast<uint8_t>((W >> 16) & 0x1Fu);
        vu.m_currentUpperInstruction = W;
        uint32_t wBits = 0u;
        std::memcpy(&wBits, &vu.m_state.vf[ft][3], sizeof(wBits));
        const int32_t limit = (wBits & 0x7F800000u) != 0u ? static_cast<int32_t>(wBits & 0x7FFFFFFFu) : 0x007FFFFF;
        uint32_t flags = 0u;
        for (uint32_t c = 0; c < 3u; ++c)
        {
            uint32_t bits = 0u;
            std::memcpy(&bits, &vu.m_state.vf[fs][c], sizeof(bits));
            if (static_cast<int32_t>(bits) > limit)
                flags |= 1u << (2u * c);
            if (static_cast<int32_t>(bits ^ 0x80000000u) > limit)
                flags |= 2u << (2u * c);
        }
        vu.queueClip(flags);
    }

    template <uint32_t W>
    static BL3_VU_AOT_INLINE void upperNop(V &vu)
    {
        vu.m_currentUpperInstruction = W;
    }

    template <uint32_t W>
    static BL3_VU_AOT_INLINE void upperGeneric(V &vu)
    {
        vu.execUpper(W);
    }

    // ---------------------------------------------------------------- lower

    template <uint8_t Dest>
    static BL3_VU_AOT_INLINE void applyDest(float *dst, const float *value)
    {
        if constexpr ((Dest & 0x8u) != 0u)
            dst[0] = value[0];
        if constexpr ((Dest & 0x4u) != 0u)
            dst[1] = value[1];
        if constexpr ((Dest & 0x2u) != 0u)
            dst[2] = value[2];
        if constexpr ((Dest & 0x1u) != 0u)
            dst[3] = value[3];
    }

    static constexpr int16_t imm11(uint32_t w) { return static_cast<int16_t>(static_cast<int32_t>(w << 21) >> 21); }

    template <uint32_t W>
    static BL3_VU_AOT_INLINE void lowerLq(V &vu, uint8_t *vuData, uint32_t dataSize)
    {
        constexpr uint8_t it = (W >> 16) & 0x1Fu;
        constexpr uint8_t is = (W >> 11) & 0xFu;
        constexpr uint8_t dest = (W >> 21) & 0xFu;
        uint32_t addr = static_cast<uint32_t>(static_cast<int32_t>(vu.m_state.vi[is] + imm11(W))) * 16u;
        addr &= (dataSize - 1);
        if (addr + 16 <= dataSize)
        {
            float tmp[4];
            std::memcpy(tmp, vuData + addr, 16);
            applyDest<dest>(vu.m_state.vf[it], tmp);
        }
    }

    // A VU store is queued with latency 1 and committed by the tick that ends its pair, before anything else
    // reads VU memory (the next pair, or XGKICK progress after the commit), so the translation stores directly.
    template <uint8_t Dest>
    static BL3_VU_AOT_INLINE void storeLanes(uint8_t *dst, const float *value)
    {
        if constexpr (Dest == 0xFu)
            std::memcpy(dst, value, 16);
        else
        {
            if constexpr ((Dest & 0x8u) != 0u)
                std::memcpy(dst + 0, value + 0, 4);
            if constexpr ((Dest & 0x4u) != 0u)
                std::memcpy(dst + 4, value + 1, 4);
            if constexpr ((Dest & 0x2u) != 0u)
                std::memcpy(dst + 8, value + 2, 4);
            if constexpr ((Dest & 0x1u) != 0u)
                std::memcpy(dst + 12, value + 3, 4);
        }
    }

    template <uint32_t W>
    static BL3_VU_AOT_INLINE void lowerSq(V &vu, uint8_t *vuData, uint32_t dataSize)
    {
        constexpr uint8_t fs = (W >> 11) & 0x1Fu;
        constexpr uint8_t it = (W >> 16) & 0xFu;
        constexpr uint8_t dest = (W >> 21) & 0xFu;
        uint32_t addr = static_cast<uint32_t>(static_cast<int32_t>(vu.m_state.vi[it] + imm11(W))) * 16u;
        addr &= (dataSize - 1);
        if (addr + 16 <= dataSize)
            storeLanes<dest>(vuData + addr, vu.m_state.vf[fs]);
    }

    template <uint32_t W>
    static BL3_VU_AOT_INLINE void lowerIaddiu(V &vu)
    {
        constexpr uint8_t it = (W >> 16) & 0xFu;
        constexpr uint8_t is = (W >> 11) & 0xFu;
        constexpr int16_t imm = static_cast<int16_t>(static_cast<int16_t>(W & 0x7FFu) | ((W >> 10) & 0x7800u));
        if constexpr (it != 0)
            vu.m_state.vi[it] = static_cast<int16_t>(vu.m_state.vi[is] + imm);
    }

    template <uint32_t W>
    static BL3_VU_AOT_INLINE void lowerIsubiu(V &vu)
    {
        constexpr uint8_t it = (W >> 16) & 0xFu;
        constexpr uint8_t is = (W >> 11) & 0xFu;
        constexpr int16_t imm = static_cast<int16_t>(static_cast<int16_t>(W & 0x7FFu) | ((W >> 10) & 0x7800u));
        if constexpr (it != 0)
            vu.m_state.vi[it] = static_cast<int16_t>(vu.m_state.vi[is] - imm);
    }

    // Lower1 integer ops (bit 31 set, funct 0x30..0x35).
    template <uint32_t W>
    static BL3_VU_AOT_INLINE void lowerIalu(V &vu)
    {
        constexpr uint8_t funct = W & 0x3Fu;
        constexpr uint8_t viT = (W >> 16) & 0xFu;
        constexpr uint8_t viS = (W >> 11) & 0xFu;
        constexpr uint8_t viD = (W >> 6) & 0xFu;
        if constexpr (funct == 0x30u)
        {
            if constexpr (viD != 0)
                vu.m_state.vi[viD] = static_cast<int16_t>(vu.m_state.vi[viS] + vu.m_state.vi[viT]);
        }
        else if constexpr (funct == 0x31u)
        {
            if constexpr (viD != 0)
                vu.m_state.vi[viD] = static_cast<int16_t>(vu.m_state.vi[viS] - vu.m_state.vi[viT]);
        }
        else if constexpr (funct == 0x32u)
        {
            constexpr int16_t imm5 = static_cast<int16_t>(static_cast<int32_t>(((W >> 6) & 0x1Fu) << 27) >> 27);
            if constexpr (viT != 0)
                vu.m_state.vi[viT] = static_cast<int16_t>(vu.m_state.vi[viS] + imm5);
        }
        else if constexpr (funct == 0x34u)
        {
            if constexpr (viD != 0)
                vu.m_state.vi[viD] = vu.m_state.vi[viS] & vu.m_state.vi[viT];
        }
        else
        {
            static_assert(funct == 0x35u);
            if constexpr (viD != 0)
                vu.m_state.vi[viD] = vu.m_state.vi[viS] | vu.m_state.vi[viT];
        }
    }

    // Lower1 special: MOVE (0x30), MR32 (0x31), LQI (0x34), SQI (0x35).
    template <uint32_t W>
    static BL3_VU_AOT_INLINE void lowerSpecial(V &vu, uint8_t *vuData, uint32_t dataSize)
    {
        constexpr uint8_t funct2 = static_cast<uint8_t>((W & 0x3u) | ((W >> 4) & 0x7Cu));
        constexpr uint8_t vfT = (W >> 16) & 0x1Fu;
        constexpr uint8_t vfS = (W >> 11) & 0x1Fu;
        constexpr uint8_t viT = (W >> 16) & 0xFu;
        constexpr uint8_t viS = (W >> 11) & 0xFu;
        constexpr uint8_t dest = (W >> 21) & 0xFu;
        if constexpr (funct2 == 0x30u)
        {
            float tmp[4];
            std::memcpy(tmp, vu.m_state.vf[vfS], 16);
            applyDest<dest>(vu.m_state.vf[vfT], tmp);
        }
        else if constexpr (funct2 == 0x31u)
        {
            float tmp[4] = {vu.m_state.vf[vfS][1], vu.m_state.vf[vfS][2], vu.m_state.vf[vfS][3], vu.m_state.vf[vfS][0]};
            applyDest<dest>(vu.m_state.vf[vfT], tmp);
        }
        else if constexpr (funct2 == 0x34u)
        {
            uint32_t addr = static_cast<uint32_t>(static_cast<uint16_t>(vu.m_state.vi[viS])) * 16u;
            addr &= (dataSize - 1);
            if (addr + 16 <= dataSize)
            {
                float tmp[4];
                std::memcpy(tmp, vuData + addr, 16);
                applyDest<dest>(vu.m_state.vf[vfT], tmp);
            }
            if constexpr (viS != 0)
                vu.m_state.vi[viS] = static_cast<int16_t>(vu.m_state.vi[viS] + 1);
        }
        else
        {
            static_assert(funct2 == 0x35u);
            uint32_t addr = static_cast<uint32_t>(static_cast<uint16_t>(vu.m_state.vi[viT])) * 16u;
            addr &= (dataSize - 1);
            if (addr + 16 <= dataSize)
                storeLanes<dest>(vuData + addr, vu.m_state.vf[vfS]);
            if constexpr (viT != 0)
                vu.m_state.vi[viT] = static_cast<int16_t>(vu.m_state.vi[viT] + 1);
        }
    }

    // ILW (VU1Interpreter::execLower 0x04): the first selected lane's low 16 bits, sign-extended.
    template <uint32_t W>
    static BL3_VU_AOT_INLINE void lowerIlw(V &vu, uint8_t *vuData, uint32_t dataSize)
    {
        constexpr uint8_t it = (W >> 16) & 0xFu;
        constexpr uint8_t is = (W >> 11) & 0xFu;
        constexpr uint8_t dest = (W >> 21) & 0xFu;
        constexpr uint32_t comp = (dest & 0x8u) ? 0u : (dest & 0x4u) ? 1u : (dest & 0x2u) ? 2u : 3u;
        uint32_t addr = static_cast<uint32_t>(static_cast<int32_t>(vu.m_state.vi[is] + imm11(W))) * 16u;
        addr &= (dataSize - 1);
        if (addr + 16 <= dataSize)
        {
            uint32_t v;
            std::memcpy(&v, vuData + addr + comp * 4u, 4);
            if constexpr (it != 0)
                vu.m_state.vi[it] = static_cast<int32_t>(static_cast<int16_t>(v & 0xFFFFu));
        }
    }

    // ISW (0x05): stored directly like SQ (see storeLanes).
    template <uint32_t W>
    static BL3_VU_AOT_INLINE void lowerIsw(V &vu, uint8_t *vuData, uint32_t dataSize)
    {
        constexpr uint8_t it = (W >> 16) & 0xFu;
        constexpr uint8_t is = (W >> 11) & 0xFu;
        constexpr uint8_t dest = (W >> 21) & 0xFu;
        uint32_t addr = static_cast<uint32_t>(static_cast<int32_t>(vu.m_state.vi[is] + imm11(W))) * 16u;
        addr &= (dataSize - 1);
        if (addr + 16 <= dataSize)
        {
            const uint32_t val = static_cast<uint32_t>(static_cast<uint16_t>(vu.m_state.vi[it] & 0xFFFF));
            float words[4];
            for (uint32_t c = 0; c < 4u; ++c)
                std::memcpy(&words[c], &val, 4);
            storeLanes<dest>(vuData + addr, words);
        }
    }

    // VU1Interpreter::readBranchVi.
    static BL3_VU_AOT_INLINE int32_t branchVi(const V &vu, uint8_t reg)
    {
        if (reg == 0u)
            return 0;
        if (vu.m_viBranchBackupValid && vu.m_viBranchBackupReg == reg)
            return vu.m_viBranchBackupValue;
        return vu.m_state.vi[reg];
    }

    template <uint32_t Pc, uint32_t W>
    static BL3_VU_AOT_INLINE void takeBranch(V &vu)
    {
        vu.m_state.branchPending = true;
        vu.m_state.branchTarget = static_cast<uint32_t>(static_cast<int32_t>(Pc + 8u) + imm11(W) * 8) & 0x3FFFu;
        vu.m_state.branchDelay = 1;
    }

    // B (0x20), BAL (0x21), IBEQ (0x28), IBNE (0x29) at a known pc.
    template <uint32_t Pc, uint32_t W>
    static BL3_VU_AOT_INLINE void lowerBranch(V &vu)
    {
        constexpr uint8_t opHi = (W >> 25) & 0x7Fu;
        constexpr uint8_t it = (W >> 16) & 0xFu;
        constexpr uint8_t is = (W >> 11) & 0xFu;
        if constexpr (opHi == 0x20u)
            takeBranch<Pc, W>(vu);
        else if constexpr (opHi == 0x21u)
        {
            if constexpr (it != 0)
                vu.m_state.vi[it] = static_cast<int32_t>((Pc + 16u) / 8u);
            takeBranch<Pc, W>(vu);
        }
        else if constexpr (opHi == 0x28u)
        {
            if (static_cast<int16_t>(branchVi(vu, is)) == static_cast<int16_t>(branchVi(vu, it)))
                takeBranch<Pc, W>(vu);
        }
        else
        {
            static_assert(opHi == 0x29u);
            if (static_cast<int16_t>(branchVi(vu, is)) != static_cast<int16_t>(branchVi(vu, it)))
                takeBranch<Pc, W>(vu);
        }
    }

    template <uint32_t W>
    static BL3_VU_AOT_INLINE void lowerGeneric(V &vu, uint8_t *vuData, uint32_t dataSize, GS &gs, PS2Memory *memory,
                                               uint32_t upperWord)
    {
        vu.execLower(W, vuData, dataSize, gs, memory, upperWord);
    }

    // Arguments of one translated run, shared by the per-pair functions of a translation.
    struct Ctx
    {
        V &vu;
        uint8_t *vuData;
        uint32_t dataSize;
        GS &gs;
        PS2Memory *memory;
        uint64_t budgetEnd;
        bool &programEnded;
        uint64_t &executedPairs;
    };
    using PairFn = bool (*)(Ctx &);

    // Executed-pair counter of a translated function, added to Ctx::executedPairs when it returns.
    struct PairCount
    {
        uint64_t &dst;
        uint64_t n = 0;
        ~PairCount() { dst += n; }
    };

    // The translated pairs of image Image from Pc on (generated, one function per group of pairs). Returns
    // false when the run must stop, true when the pc left the group.
    template <int Image, uint32_t Pc>
    static bool pair(Ctx &c);

    // Runs translated pairs until one stops the run or the pc reaches a pair without a translation
    // (the interpreter then continues from that pc).
    static BL3_VU_AOT_INLINE void dispatch(const PairFn *table, Ctx &c)
    {
        for (;;)
        {
            const uint32_t pc = c.vu.m_state.pc;
            if ((pc & 7u) != 0u || pc >= 0x4000u)
                return;
            const PairFn fn = table[pc >> 3];
            if (fn == nullptr || !fn(c))
                return;
        }
    }

    template <int Image>
    static void runImage(V &vu, uint8_t *vuData, uint32_t dataSize, GS &gs, PS2Memory *memory, uint64_t budgetEnd,
                         bool &programEnded, uint64_t &executedPairs);
};
