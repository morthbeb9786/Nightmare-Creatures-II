import math, random
def make_path(seed=7, hz=60, max_t=9.0):
    """chaotic bat flight: darting, sudden turns, swoops and glides, then it escapes up and off to the right.
    returns [(t, x, y, scale, wingphase)] sampled at hz (scene is 960x540)"""
    r = random.Random(seed)
    x, y = 150.0, 300.0; ang = -0.9; spd = 150.0
    turn = 0.0; target_turn = 0.0; target_spd = 170.0
    next_jink = 0.0; wp = 0.0; out = []; t = 0.0; dt = 1.0 / hz
    while t < max_t:
        if t >= next_jink:                                   # a new dart: abrupt new direction and speed
            target_turn = r.choice([-1, 1]) * r.uniform(3.0, 9.0)
            if r.random() < 0.35 and t < 3.2: ang += r.choice([-1, 1]) * r.uniform(0.5, 1.1)   # a sharp flick
            target_spd = r.choice([70, 110, 200, 260, 330]) * r.uniform(0.85, 1.15)
            next_jink = t + r.uniform(0.07, 0.30)
        turn += (target_turn - turn) * min(1.0, dt * 18)     # turn rate eases toward the dart
        spd += (target_spd - spd) * min(1.0, dt * 4)
        # keep it in the picture early, then pull it up and right and out
        k = min(1.0, max(0.0, (t - 3.2) / 1.2))
        tx, ty = (480 + 220 * math.sin(t * 0.9), 240 + 90 * math.sin(t * 1.3 + 1)) if k < 1 else (1100, -80)
        want = math.atan2(ty - y, tx - x)
        da = (want - ang + math.pi) % (2 * math.pi) - math.pi
        pull = 0.8 + 6.0 * k
        ang += (turn * (1 - 0.6 * k) + da * pull) * dt
        # little vertical bob from the wing beats
        wp += dt * (13 + 9 * abs(turn) / 9 + (4 if spd > 250 else 0))
        x += math.cos(ang) * spd * dt; y += math.sin(ang) * spd * dt + 20 * math.sin(wp * 2 * math.pi * 0.5) * dt
        if k < 1: y = max(y, 10)
        y = min(y, 470)
        s = 1.0 - 0.72 * k * min(1.0, (t - 3.2) / 3.0) if t > 3.2 else 1.0
        out.append((t, x, y, max(0.18, s), wp))
        t += dt
        if x > 1000 or y < -60: break
    return out
if __name__ == '__main__':
    p = make_path(); print(len(p), 'samples', round(p[-1][0], 2), 's')
