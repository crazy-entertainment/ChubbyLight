// A finite supply of desktops. Recursion is cheaper on this side of the network.
uniform sampler2D picture;
uniform sampler2D duck;
uniform vec2 centre;
uniform float aspect;
uniform float time;
varying vec2 uv;

mat2 rotateBy(float a) {
    float c = cos(a), s = sin(a);
    return mat2(c, s, -s, c);
}

float noiseAt(vec2 p) {
    vec3 q = fract(p.xyx * vec3(0.1031, 0.1030, 0.0973));
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

vec3 starlight(vec2 p) {
    vec2 grid = p * 68.0;
    float seed = noiseAt(floor(grid));
    vec2 d = fract(grid) - vec2(fract(seed * 32.0), fract(seed * 71.0));
    return vec3(0.72, 0.81, 1.0) * smoothstep(0.84, 1.0, seed) *
        exp(-dot(d,d) * 235.0) * (0.65 + 0.35 * sin(2.0*time + 50.0*seed));
}

vec3 desktop(vec2 p, float split) {
    vec2 axis = vec2(aspect, 1.0);
    vec2 sampleAt = p / axis + 0.5;
    vec2 edge = abs(sampleAt - 0.5);
    float mask = 1.0 - smoothstep(0.495, 0.50, max(edge.x, edge.y));
    return mask * vec3(texture2D(picture, sampleAt + p * split).r,
                       texture2D(picture, sampleAt).g,
                       texture2D(picture, sampleAt - p * split).b);
}

void main() {
    vec2 axis = vec2(aspect, 1.0);
    float pull = smoothstep(0.1, 4.6, time);
    float collapse = smoothstep(6.0, 9.2, time);
    vec2 origin = mix(vec2(0.5), centre, 0.76 * pull * (1.0 - collapse));
    vec2 p = (uv - origin) * axis;
    float r = max(0.0005, length(p));
    float bend = pull / (0.08 + r);
    vec2 warped = rotateBy(bend * (0.55 + time * 0.28)) * p;
    vec3 space = starlight(warped) * pull;
    vec3 colour = space;

    // Nested copies shrink towards the same point. Fullscreen mirrors need this too:
    // two identical fullscreen rectangles are just one very expensive rectangle.
    vec2 at = warped / max(0.003, (1.0 - collapse) * (1.0 - 0.25 * pull));
    float layer = 1.0;
    for (int i = 0; i < 7; ++i) {
        vec2 bounds = abs(at / axis);
        if (max(bounds.x, bounds.y) > 0.505) break;
        vec3 image = desktop(at, 0.012 * bend);
        colour = mix(colour, image * layer, i == 0 ? 1.0 : smoothstep(0.0, 1.8, time));
        at = rotateBy(0.13 * pull) * at * 1.66;
        layer *= 0.88;
    }
    colour = mix(colour, space, 0.82 * smoothstep(3.2, 7.1, time));

    float radius = 0.145 * smoothstep(1.8, 5.1, time) * (1.0 - collapse);
    float glow = smoothstep(1.8, 3.4, time) * (1.0 - smoothstep(8.6, 9.3, time));
    float rim = abs(r - radius);
    vec2 plane = rotateBy(0.22) * p;
    plane.y += 0.52 * radius * exp(-abs(plane.x) * 9.0);
    float orbit = length(plane * vec2(1.0, 4.8));
    float bands = 0.72 + 0.28 * sin(orbit * 260.0 - time * 2.5 + 6.0 * atan(plane.y, plane.x));
    float disc = exp(-abs(orbit - 1.56 * radius) * 16.0) * bands;
    vec3 fire = mix(vec3(1.0, 0.38, 0.21), vec3(0.58, 0.37, 1.0), smoothstep(-0.27, 0.27, p.x));
    colour += fire * glow * (1.65 * disc + 0.48 * exp(-rim * 22.0));
    colour *= smoothstep(radius - 0.002, radius + 0.001, r);
    colour += vec3(1.0, 0.88, 0.74) * glow * exp(-rim * 470.0) * 1.55;
    colour *= 1.0 - smoothstep(9.0, 9.6, time);

    // Nobody told the duck about conservation of mass.
    float flight = smoothstep(9.65, 12.55, time);
    float gulp = smoothstep(11.65, 12.65, time);
    vec2 path = vec2(-0.23 + 0.39 * flight, -0.09 * sin(6.28 * flight)) * (1.0 - gulp);
    vec2 sprite = rotateBy(0.28 * sin(time * 3.0) + 6.28 * gulp) * (p - path);
    sprite /= vec2(0.079, 0.11) * max(0.001, 1.0 - gulp);
    if (time > 9.65 && max(abs(sprite.x), abs(sprite.y)) < 0.5) {
        vec4 bird = texture2D(duck, sprite + 0.5);
        colour = mix(colour, bird.rgb, bird.a * smoothstep(9.65, 10.2, time));
    }
    gl_FragColor = vec4(colour, 1.0);
}
