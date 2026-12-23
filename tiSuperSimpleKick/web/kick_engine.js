/* kick_engine.js — line-for-line JavaScript port of ../kick_voice.cpp, so the
 * browser demo plays the same engine the module runs. Keep in step with the
 * C++: every constant and every stage below has the same name and order.
 * tools/compare_js.js renders both and checks they match sample for sample. */
(function (root) {
  "use strict";
  const K_MIX = 0, K_TIME = 1, K_FBK = 2, K_VERB = 3, K_SIZE = 4, K_LPF = 5;

  const kDecayMin = 0.06, kDecayMax = 5, kDecayToTau = 1 / 6.9078;
  const kDepthMin = 0.0015, kDepthMax = 0.25;
  const kClickOct = 5, kSweepPeakHz = 6000;
  const kAttackMin = 0.0002, kAttackMax = 0.015;
  const kRetrigFade = 0.001, kEnvFloor = 1e-5, kDuckThresh = 0.03;
  const kRangeSmall = 24, kRangeLarge = 60, kFineSt = 1;
  const kFoldSpan = 5, kFoldBias = 0.45, kHarmAmt = 2.0, kAliasHz = 20000;
  const kHalfPi = 1.5707963, kJ0Size = 256, kJ0Max = 16, kDcHz = 5;
  const kFoldLimMin = 1, kFoldLimSpan = 2, kDriveFull = 0.25;
  const kClipGainMax = 30, kKneeLo = 0.75;
  const kToneMin = 300, kToneMax = 20000;
  const kHpfMin = 20, kHpfMax = 120, kHpfOff = 0.08;
  const kTransDecay = 0.004, kTransGain = 0.5, kTransHp = 0.15;
  const kTrimMinDb = -12, kOutGain = 0.85;
  const TWOPI_F = 6.28318530718;

  const IDLE = 0, FADE = 1, ATTACK = 2, HOLD = 3, DECAY = 4;

  const Clamp01f = (x) => (x < 0 ? 0 : x > 1 ? 1 : x);
  const MapLin = (x, lo, hi) => lo + Clamp01f(x) * (hi - lo);
  const MapExp = (x, lo, hi) => lo * Math.pow(hi / lo, Clamp01f(x));
  const UnmapExp = (v, lo, hi) => Clamp01f(Math.log(v / lo) / Math.log(hi / lo));
  const mtof = (m) => 440 * Math.pow(2, (m - 69) / 12);
  const DecayCoef = (t, sr) => (t < 0.00005 ? 0 : Math.exp(-1 / (t * sr)));

  function KneeClip(y) {
    const a = y < 0 ? -y : y;
    if (a <= kKneeLo) return y;
    const w = (1 - kKneeLo) * 2, u = a - kKneeLo;
    const v = u >= w ? 1 : kKneeLo + u - (u * u) / (2 * w);
    return y < 0 ? -v : v;
  }
  function SoftLimit(y) {
    const a = y < 0 ? -y : y;
    if (a <= kKneeLo) return y;
    const w = 1 - kKneeLo, v = kKneeLo + w * Math.tanh((a - kKneeLo) / w);
    return y < 0 ? -v : v;
  }

  class KickVoice {
    Init(sr) {
      this.sr_ = sr; this.sr_recip_ = 1 / sr; this.rng_ = 0x2545f491;
      this.dc_r_ = Math.exp((-6.2831853 * kDcHz) / sr); this.dc_x_ = this.dc_y_ = 0;
      this.j0_ = new Float32Array(kJ0Size + 1); this.j1_ = new Float32Array(kJ0Size + 1);
      for (let i = 0; i <= kJ0Size; i++) {
        const a = Math.fround((kJ0Max * i) / kJ0Size);
        let c0 = 0, c1 = 0;
        for (let j = 0; j < 128; j++) {
          const t = (3.14159265358979 * (j + 0.5)) / 128;
          c0 += Math.cos(a * Math.sin(t)); c1 += Math.cos(t - a * Math.sin(t));
        }
        this.j0_[i] = c0 / 128; this.j1_[i] = c1 / 128;
      }
      this.hp_lp_ = 0; this.tone_lp_ = 0;
      this.SetHpf(30); this.hpf_on_ = false;
      this.hp1_y_ = this.hp1_x_ = 0; this.bq_x1_ = this.bq_x2_ = this.bq_y1_ = this.bq_y2_ = 0;
      this.stage_ = IDLE; this.amp_ = 0; this.fade_ = 1; this.ph_ = 0; this.p_ = 0; this.trans_ = 0;
      this.trans_coef_ = 0;
      this.f0_ = 48; this.click_oct_ = 1; this.p_coef_ = DecayCoef(0.025, sr); this.curve_ = 0;
      this.att_step_ = 1 / (0.0005 * sr); this.dec_coef_ = DecayCoef(0.6 * kDecayToTau, sr);
      this.fade_step_ = Math.fround(1 / (kRetrigFade * sr)); /* float, as the C++: the countdown must land on the same sample */ this.gate_mode_ = false; this.gate_ = false;
      this.drive_ = 0.4; this.blend_ = 0; this.accent_amt_ = 0.5; this.vel_drive_ = 0.5;
      this.trans_amt_ = 0; this.tone_a_ = 1; this.trim_ = 1; this.level_ = 0.8;
      this.vel_ = 0.8; this.pend_vel_ = 0.8; this.pend_accent_ = false; this.pending_ = false;
      this.hit_drive_ = this.drive_; this.pre_ = this.post_ = 1; this.lim_makeup_ = 1;
    }

    Defaults(layer) {
      const out = new Array(6);
      if (layer === 0) {
        out[K_MIX] = UnmapExp(0.6, kDecayMin, kDecayMax); out[K_TIME] = (31 - 24) / kRangeSmall;
        out[K_FBK] = UnmapExp(0.025, kDepthMin, kDepthMax); out[K_VERB] = 0.45;
        out[K_SIZE] = 0.4; out[K_LPF] = 0.8;
      } else if (layer === 1) {
        out[K_MIX] = UnmapExp(0.0005, kAttackMin, kAttackMax); out[K_TIME] = 0.5;
        out[K_FBK] = 0; out[K_VERB] = 0; out[K_SIZE] = 0;
        out[K_LPF] = UnmapExp(8000, kToneMin, kToneMax);
      } else {
        out[K_MIX] = 0; out[K_TIME] = 0; out[K_FBK] = 0; out[K_VERB] = 0.5; out[K_SIZE] = 0.5; out[K_LPF] = 1;
      }
      return out;
    }

    DuckGate() { return this.amp_ > kDuckThresh; }

    SetControls(c) {
      this.gate_mode_ = c.alt2[K_MIX] >= 0.5;
      const range = c.alt2[K_TIME] >= 0.5 ? kRangeLarge : kRangeSmall;
      const hpf = c.alt2[K_FBK];
      this.hpf_on_ = hpf > kHpfOff;
      if (this.hpf_on_) this.SetHpf(MapExp((hpf - kHpfOff) / (1 - kHpfOff), kHpfMin, kHpfMax));
      this.accent_amt_ = c.alt2[K_VERB]; this.vel_drive_ = c.alt2[K_SIZE];
      this.trim_ = Math.pow(10, MapLin(c.alt2[K_LPF], kTrimMinDb, 0) / 20);

      const fine = MapLin(c.alt[K_TIME], -kFineSt, kFineSt);
      const semi = (c.p[K_TIME] - 0.5) * range;
      this.f0_ = mtof(c.note + semi + fine);

      this.dec_coef_ = DecayCoef(MapExp(c.p[K_MIX], kDecayMin, kDecayMax) * kDecayToTau, this.sr_);
      this.p_coef_ = DecayCoef(MapExp(c.p[K_FBK], kDepthMin, kDepthMax), this.sr_);
      const ck = Clamp01f(c.p[K_VERB]);
      this.click_oct_ = ck * ck * kClickOct;
      this.drive_ = Clamp01f(c.p[K_SIZE]);
      this.level_ = Clamp01f(c.p[K_LPF]);

      this.att_step_ = 1 / (MapExp(c.alt[K_MIX], kAttackMin, kAttackMax) * this.sr_);
      this.curve_ = Clamp01f(c.alt[K_FBK]);
      this.trans_amt_ = Clamp01f(c.alt[K_VERB]);
      this.blend_ = Clamp01f(c.alt[K_SIZE]);
      const fc = MapExp(c.alt[K_LPF], kToneMin, kToneMax);
      this.tone_a_ = 1 - Math.exp(-6.2831853 * fc * this.sr_recip_);
      if (this.tone_a_ > 1) this.tone_a_ = 1;

      this.gate_ = c.gate;
      if (c.gate_on) {
        this.pend_vel_ = this.level_; this.pend_accent_ = c.accent;
        if (this.stage_ !== IDLE && this.amp_ > 0.05) { this.stage_ = FADE; this.pending_ = true; }
        else this.StartHit();
      }
    }

    Process() {
      switch (this.stage_) {
        case FADE:
          this.amp_ *= this.dec_coef_; this.fade_ = Math.fround(this.fade_ - this.fade_step_);
          if (this.fade_ <= 0) {
            this.fade_ = 0;
            if (this.pending_) this.StartHit();
            else { this.stage_ = IDLE; this.amp_ = 0; }
          }
          break;
        case ATTACK:
          this.amp_ += this.att_step_;
          if (this.amp_ >= 1) { this.amp_ = 1; this.stage_ = this.gate_mode_ && this.gate_ ? HOLD : DECAY; }
          break;
        case HOLD:
          if (!this.gate_) this.stage_ = DECAY;
          break;
        case DECAY:
          this.amp_ *= this.dec_coef_;
          if (this.amp_ < kEnvFloor) { this.amp_ = 0; this.stage_ = IDLE; }
          break;
      }

      let x = 0;
      if (this.stage_ !== IDLE) {
        this.p_ *= this.p_coef_;
        let pe = this.p_;
        if (this.curve_ > 0.001) pe += this.curve_ * (Math.sqrt(this.p_) - this.p_);
        let f = this.f0_ * Math.pow(2, this.click_oct_ * pe);
        if (f > kSweepPeakHz) f = kSweepPeakHz;
        this.ph_ += f * this.sr_recip_;
        this.ph_ -= Math.floor(this.ph_);
        const s = Math.sin(this.ph_ * TWOPI_F);
        const e = this.amp_ * this.pre_;
        x = s * e;

        if (this.hit_drive_ > 0.001) {
          const d = this.hit_drive_, dd = d * d;
          const g = 1 + kFoldSpan * d * Math.sqrt(e > 0 ? e : 0);
          let a = kHalfPi * g;
          const amax = kAliasHz / f;
          if (a > amax) a = amax > kHalfPi ? amax : kHalfPi;
          const b = kFoldBias * d, ab = a * b;
          const fi = a * (kJ0Size / kJ0Max);
          let j0, j1;
          if (fi >= kJ0Size) { j0 = this.j0_[kJ0Size]; j1 = this.j1_[kJ0Size]; }
          else {
            const i = fi | 0, t = fi - i;
            j0 = this.j0_[i] + t * (this.j0_[i + 1] - this.j0_[i]);
            j1 = this.j1_[i] + t * (this.j1_[i + 1] - this.j1_[i]);
          }
          const h = Math.sin(a * (s + b)) - Math.sin(ab) * j0 - 2 * j1 * Math.cos(ab) * s;
          const fy = s + kHarmAmt * d * h;
          const lim = kFoldLimMin + kFoldLimSpan * d;
          const fold = Math.tanh(fy * e * lim) * this.lim_makeup_;
          const clip = KneeClip(x * (1 + dd * d * kClipGainMax));
          const wet = fold + this.blend_ * (clip - fold);
          let mix = d / kDriveFull;
          if (mix > 1) mix = 1;
          x += mix * (wet - x);
        }

        if (this.trans_ > 0.0005) {
          this.rng_ = (Math.imul(this.rng_, 1664525) + 1013904223) >>> 0;
          const n = (this.rng_ | 0) * 4.656613e-10;
          this.hp_lp_ += kTransHp * (n - this.hp_lp_);
          x += (n - this.hp_lp_) * this.trans_ * this.trans_amt_ * kTransGain;
          this.trans_ *= this.trans_coef_;
        }
      }

      x *= this.fade_;

      this.tone_lp_ += this.tone_a_ * (x - this.tone_lp_);
      x = this.tone_lp_;
      if (this.hpf_on_) x = this.Hpf3(x);
      const dc = x - this.dc_x_ + this.dc_r_ * this.dc_y_;
      this.dc_x_ = x; this.dc_y_ = dc; x = dc;

      x *= this.post_ * this.trim_ * kOutGain;
      return SoftLimit(x);
    }

    StartHit() {
      this.pending_ = false;
      this.vel_ = this.pend_vel_;
      let d = this.drive_;
      if (this.pend_accent_) { this.vel_ = 1; d += this.accent_amt_; }
      this.hit_drive_ = Clamp01f(d);
      const lim = kFoldLimMin + kFoldLimSpan * this.hit_drive_;
      this.lim_makeup_ = 1 / Math.tanh(lim);
      this.pre_ = 1 + this.vel_drive_ * (this.vel_ - 1);
      this.post_ = this.pre_ > 0.001 ? this.vel_ / this.pre_ : 0;
      this.ph_ = 0; this.p_ = 1; this.amp_ = 0; this.fade_ = 1;
      this.stage_ = ATTACK; this.trans_ = 1;
      this.trans_coef_ = DecayCoef(kTransDecay, this.sr_);
    }

    SetHpf(fc) {
      const w = 6.2831853 * fc * this.sr_recip_;
      this.hp1_a_ = Math.exp(-w);
      const cw = Math.cos(w), sw = Math.sin(w), al = sw / 2, a0 = 1 + al;
      this.bq_b0_ = (1 + cw) / 2 / a0; this.bq_b1_ = -(1 + cw) / a0; this.bq_b2_ = this.bq_b0_;
      this.bq_a1_ = (-2 * cw) / a0; this.bq_a2_ = (1 - al) / a0;
    }

    Hpf3(x) {
      const y1 = this.hp1_a_ * (this.hp1_y_ + x - this.hp1_x_);
      this.hp1_x_ = x; this.hp1_y_ = y1;
      const y = this.bq_b0_ * y1 + this.bq_b1_ * this.bq_x1_ + this.bq_b2_ * this.bq_x2_
              - this.bq_a1_ * this.bq_y1_ - this.bq_a2_ * this.bq_y2_;
      this.bq_x2_ = this.bq_x1_; this.bq_x1_ = y1; this.bq_y2_ = this.bq_y1_; this.bq_y1_ = y;
      return y;
    }
  }

  const api = { KickVoice, MapExp, MapLin, UnmapExp, mtof,
    consts: { kDecayMin, kDecayMax, kDepthMin, kDepthMax, kClickOct, kAttackMin, kAttackMax,
      kRangeSmall, kRangeLarge, kFineSt, kToneMin, kToneMax, kHpfMin, kHpfMax, kHpfOff, kTrimMinDb } };
  if (typeof module !== "undefined" && module.exports) module.exports = api;
  else root.KickEngine = api;
})(this);
