// language: C11, file: render.c, target: linux x86_64, clang -O3 -pthread
// Volumetric render of the Sun from today to the white dwarf, 5 Gyr compressed.
// The program emits H.264 into frames.bin + frames.txt; pack.py muxes a plain
// MP4 out of that. No ffmpeg, no GPU, no image libraries.

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <pthread.h>
#include <time.h>

#include "encode.h"          /* W, H, FPS come from -D flags */

#define PI 3.14159265358979323846

typedef struct { double x, y, z; } V3;
static inline V3 v3(double x, double y, double z) { V3 r = {x, y, z}; return r; }
static inline V3 vadd(V3 a, V3 b) { return v3(a.x+b.x, a.y+b.y, a.z+b.z); }
static inline V3 vsub(V3 a, V3 b) { return v3(a.x-b.x, a.y-b.y, a.z-b.z); }
static inline V3 vmul(V3 a, double s) { return v3(a.x*s, a.y*s, a.z*s); }
static inline double vdot(V3 a, V3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
static inline double vlen(V3 a) { return sqrt(vdot(a,a)); }
static inline V3 vnorm(V3 a) { double l = vlen(a); return l > 1e-30 ? vmul(a, 1.0/l) : v3(0,0,1); }
static inline V3 vmix(V3 a, V3 b, double t) { return vadd(a, vmul(vsub(b,a), t)); }
static inline double clamp(double x, double lo, double hi) { return x < lo ? lo : (x > hi ? hi : x); }
static inline double sq(double x) { return x*x; }
static inline double smoothstep(double e0, double e1, double x) {
    double t = clamp((x-e0)/(e1-e0), 0.0, 1.0);
    return t*t*(3.0-2.0*t);
}

/* ---------------------------------------------------------------- noise --- */

static inline uint32_t ihash(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU;
    x ^= x >> 15; x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}
static inline double h01(uint32_t x) { return ihash(x)*(1.0/4294967296.0); }

/* Gradient noise, not value noise: value noise reads as cloud, gradient noise
   keeps the ridges and cusps that make convection look like convection. */
static const double GR[12][3] = {
    { 1, 1, 0}, {-1, 1, 0}, { 1,-1, 0}, {-1,-1, 0},
    { 1, 0, 1}, {-1, 0, 1}, { 1, 0,-1}, {-1, 0,-1},
    { 0, 1, 1}, { 0,-1, 1}, { 0, 1,-1}, { 0,-1,-1},
};

static inline double gdot(int ix, int iy, int iz, double x, double y, double z) {
    uint32_t h = ihash((uint32_t)ix*0x9e3779b1U ^ (uint32_t)iy*0x85ebca6bU ^ (uint32_t)iz*0xc2b2ae35U);
    const double *g = GR[h % 12];
    return g[0]*x + g[1]*y + g[2]*z;
}

static double vnoise(V3 p) {
    double fx = floor(p.x), fy = floor(p.y), fz = floor(p.z);
    int ix = (int)fx, iy = (int)fy, iz = (int)fz;
    double x = p.x-fx, y = p.y-fy, z = p.z-fz;
    double ux = x*x*x*(x*(x*6-15)+10);
    double uy = y*y*y*(y*(y*6-15)+10);
    double uz = z*z*z*(z*(z*6-15)+10);
    double n000 = gdot(ix,   iy,   iz,   x,   y,   z);
    double n100 = gdot(ix+1, iy,   iz,   x-1, y,   z);
    double n010 = gdot(ix,   iy+1, iz,   x,   y-1, z);
    double n110 = gdot(ix+1, iy+1, iz,   x-1, y-1, z);
    double n001 = gdot(ix,   iy,   iz+1, x,   y,   z-1);
    double n101 = gdot(ix+1, iy,   iz+1, x-1, y,   z-1);
    double n011 = gdot(ix,   iy+1, iz+1, x,   y-1, z-1);
    double n111 = gdot(ix+1, iy+1, iz+1, x-1, y-1, z-1);
    double a0 = n000+(n100-n000)*ux, a1 = n010+(n110-n010)*ux;
    double b0 = n001+(n101-n001)*ux, b1 = n011+(n111-n011)*ux;
    double c0 = a0+(a1-a0)*uy,       c1 = b0+(b1-b0)*uy;
    return (c0+(c1-c0)*uz)*0.5 + 0.5;
}

static double fbm(V3 p, int oct) {
    double s = 0.0, a = 0.5, f = 1.0;
    for (int i = 0; i < oct; i++) { s += a*vnoise(vmul(p,f)); f *= 2.03; a *= 0.5; }
    return s;
}

/* ------------------------------------------------------------ blackbody --- */
/* Wyman, Sloan, Shirley (2013) multi-lobe fit of the CIE 1931 observer behind
   Planck's law. The colour of every star in this film is computed, not picked. */

static double cie_x(double w) {
    double t1 = (w-442.0)*((w<442.0)?0.0624:0.0374);
    double t2 = (w-599.8)*((w<599.8)?0.0264:0.0323);
    double t3 = (w-501.1)*((w<501.1)?0.0490:0.0382);
    return 0.362*exp(-0.5*t1*t1)+1.056*exp(-0.5*t2*t2)-0.065*exp(-0.5*t3*t3);
}
static double cie_y(double w) {
    double t1 = (w-568.8)*((w<568.8)?0.0213:0.0247);
    double t2 = (w-530.9)*((w<530.9)?0.0613:0.0322);
    return 0.821*exp(-0.5*t1*t1)+0.286*exp(-0.5*t2*t2);
}
static double cie_z(double w) {
    double t1 = (w-437.0)*((w<437.0)?0.0845:0.0278);
    double t2 = (w-459.0)*((w<459.0)?0.0385:0.0725);
    return 1.217*exp(-0.5*t1*t1)+0.681*exp(-0.5*t2*t2);
}

#define TMIN 400.0
#define TMAX 300000.0
#define TN   2048
static V3 bbtab[TN];

static void build_blackbody(void) {
    const double hc_k = 1.4387769e7;    /* h*c/k, nm*K */
    for (int i = 0; i < TN; i++) {
        double T = TMIN*pow(TMAX/TMIN, (double)i/(TN-1));
        double X = 0, Y = 0, Z = 0;
        for (double w = 360.0; w <= 830.0; w += 2.0) {
            double x = hc_k/(w*T);
            if (x > 60.0) continue;
            double B = 1.0/(pow(w*1e-9, 5.0)*(exp(x)-1.0));
            X += B*cie_x(w); Y += B*cie_y(w); Z += B*cie_z(w);
        }
        double r =  3.2406*X - 1.5372*Y - 0.4986*Z;
        double g = -0.9689*X + 1.8758*Y + 0.0415*Z;
        double b =  0.0557*X - 0.2040*Y + 1.0570*Z;
        if (r < 0) r = 0; if (g < 0) g = 0; if (b < 0) b = 0;
        double s = (Y > 1e-30) ? 1.0/Y : 0.0;
        bbtab[i] = v3(r*s, g*s, b*s);
    }
}

static V3 blackbody(double T) {
    double f = log(clamp(T, TMIN, TMAX)/TMIN)/log(TMAX/TMIN);
    double x = f*(TN-1);
    int i = (int)x; if (i < 0) i = 0; if (i > TN-2) i = TN-2;
    return vmix(bbtab[i], bbtab[i+1], x-i);
}

/* ------------------------------------------------------------- timeline --- */
/* Radius in today's solar radii, temperature in kelvin, loss is the fraction
   of the envelope already gone, camd is the camera distance in solar radii,
   exp is the exposure for that act. */

typedef struct { double u, R, T, spots, loss, camd, exp; } Key;
static const Key KEYS[] = {
    {0.00,   1.00,   5772, 0.40, 0.00,  3.10, 0.62},
    {0.10,   1.35,   5600, 0.55, 0.00,  3.40, 0.60},
    {0.18,   4.20,   5000, 0.35, 0.02,  5.20, 0.50},
    {0.28,  26.00,   4100, 0.18, 0.10,  9.50, 0.40},
    {0.40, 168.00,   3200, 0.10, 0.46, 12.00, 0.30},
    {0.47, 140.00,   3300, 0.12, 0.58, 11.00, 0.32},
    {0.53,  11.00,   6200, 0.04, 0.12,  6.20, 0.50},
    {0.60,  24.00,   5100, 0.05, 0.38,  9.00, 0.44},
    {0.67,  62.00,   3300, 0.03, 0.88, 14.00, 0.32},
    {0.72,  48.00,   3100, 0.02, 1.00, 20.00, 0.40},
    {0.80,   0.90, 92000, 0.00, 1.00, 26.00, 0.55},
    {0.88,   0.34, 61000, 0.00, 1.00, 25.00, 0.62},
    {0.95,   0.14, 24000, 0.00, 1.00, 23.00, 0.72},
    {1.00,   0.11, 12000, 0.00, 1.00, 22.00, 0.80},
};
#define NKEYS (int)(sizeof(KEYS)/sizeof(KEYS[0]))

typedef struct { double R, T, spots, loss, camd, exp; } State;

static State state_at(double u) {
    u = clamp(u, 0.0, 1.0);
    int i = 0;
    while (i < NKEYS-2 && u > KEYS[i+1].u) i++;
    double span = KEYS[i+1].u - KEYS[i].u;
    double e = span > 0 ? smoothstep(0.0, 1.0, (u-KEYS[i].u)/span) : 0.0;
    State s;
    /* everything interpolates geometrically: growth reads as continuous when
       the log moves linearly, not the value */
    s.R    = exp(log(KEYS[i].R)    + (log(KEYS[i+1].R)    - log(KEYS[i].R))    * e);
    s.camd = exp(log(KEYS[i].camd) + (log(KEYS[i+1].camd) - log(KEYS[i].camd)) * e);
    s.T    = exp(log(KEYS[i].T)    + (log(KEYS[i+1].T)    - log(KEYS[i].T))    * e);
    s.exp  = exp(log(KEYS[i].exp)  + (log(KEYS[i+1].exp)  - log(KEYS[i].exp))  * e);
    s.spots = KEYS[i].spots + (KEYS[i+1].spots - KEYS[i].spots)*e;
    s.loss  = KEYS[i].loss  + (KEYS[i+1].loss  - KEYS[i].loss) *e;
    return s;
}

/* The shed envelope leaves at the AGB radius and keeps expanding while the
   core collapses. Compressed: the real shell would span a light year. */
static double nebula_radius(double u) {
    if (u < 0.66) return 0.0;
    double x = (u-0.66)/0.34;
    return 56.0*(1.0 + 0.38*pow(x, 0.70));
}

/* ---------------------------------------------------------------- camera --- */

typedef struct { V3 pos, fwd, right, up; double fov; } Camera;

static Camera camera_at(double u) {
    Camera c;
    State s = state_at(u);
    double yaw   = -0.34 + 0.78*u;
    double pitch = 0.10 + 0.05*sin(u*3.1);
    double Nr    = nebula_radius(u);
    /* keep the lens outside both the star and the shell it throws off */
    double d = s.camd;
    if (d < s.R*2.2) d = s.R*2.2;
    if (Nr > 0 && d < Nr*1.85) d = Nr*1.85;
    c.pos = v3(d*cos(pitch)*sin(yaw), d*sin(pitch), d*cos(pitch)*cos(yaw));
    c.fwd = vnorm(vmul(c.pos, -1.0));
    V3 wup = v3(0, 1, 0);
    c.right = vnorm(v3(c.fwd.y*wup.z - c.fwd.z*wup.y,
                       c.fwd.z*wup.x - c.fwd.x*wup.z,
                       c.fwd.x*wup.y - c.fwd.y*wup.x));
    c.up = v3(c.right.y*c.fwd.z - c.right.z*c.fwd.y,
              c.right.z*c.fwd.x - c.right.x*c.fwd.z,
              c.right.x*c.fwd.y - c.right.y*c.fwd.x);
    c.fov = 0.72;
    return c;
}

/* ------------------------------------------------------------ raytracing --- */

static double g_time;    /* seconds into the film, drives the flow */

static double granulation(V3 n, double scale) {
    double a = g_time*0.16;
    V3 p = v3(n.x*cos(a) - n.z*sin(a), n.y, n.x*sin(a) + n.z*cos(a));
    double big  = fbm(vmul(p, scale), 3);
    double fine = vnoise(vmul(p, scale*3.7));
    /* sharpen so the intergranular lanes read as dark cracks, not haze */
    return smoothstep(0.20, 0.80, big*0.62 + fine*0.38);
}

/* Photosphere. Blackbody is normalised to unit luminance, so relative
   brightness is carried explicitly: a granule 5% hotter is 22% brighter. */
static V3 photosphere(V3 n, const State *s, double u) {
    /* the exposed core has no photosphere worth resolving: kill the
       convection once the envelope is gone, or it reads as a marble */
    double conv = (1.0 + 1.6*s->loss)*(1.0 - smoothstep(0.70, 0.775, u));
    double g  = granulation(n, 8.0);
    /* giants convect in a handful of huge cells rather than a fine mesh */
    double g2 = smoothstep(0.22, 0.78, fbm(vmul(n, 2.1), 2));
    double dT = ((g-0.5)*0.13 + (g2-0.5)*0.11*(1.0 + 2.0*s->loss))*conv;
    double T  = s->T*(1.0 + dT);
    double bright = pow(T/s->T, 4.0);

    double lat  = asin(clamp(n.y, -1.0, 1.0));
    double band = exp(-sq(lat/0.42)) + 0.55*exp(-sq((fabs(lat)-0.55)/0.30));
    double spot = fbm(v3(n.x*11.0, n.y*17.0, n.z*11.0), 3);
    double cover = smoothstep(0.66 - 0.14*s->spots, 0.80, spot)*band*s->spots
                   *(1.0 - smoothstep(0.70, 0.775, u));
    T *= (1.0 - 0.42*cover);
    bright *= (1.0 - 0.62*cover);
    return vmul(blackbody(T), bright);
}

static void volume_sample(V3 p, const State *s, double u, V3 *emit, double *ext) {
    *emit = v3(0,0,0);
    *ext  = 0.0;
    double r = vlen(p);
    double R = s->R;

    if (R > 0.02) {
        /* Emission is integrated along the ray, so a resolved body would get
           brighter as it grows. Dividing by R keeps surface brightness fixed:
           a red giant is not brighter per square arcsecond than the Sun. */
        double inv = 1.0/R;
        if (r > R*0.99 && r < R*4.5) {
            V3 d = vmul(p, 1.0/r);
            double q      = R/r;
            double fall   = q*q*q;                 /* r^-3, tight falloff */
            double stream = 0.30 + 1.30*fbm(vmul(d, 6.5), 3);
            double rho    = fall*stream*0.20*(1.0 + 2.2*s->loss)*inv;
            V3 c = vadd(vmul(v3(0.68, 0.80, 1.00), 0.90), vmul(v3(0.30, 1.00, 0.45), 0.10));
            *emit = vadd(*emit, vmul(c, rho));
        }
        /* prominences: cool plasma on discrete loops above the limb */
        if (r > R*1.005 && r < R*1.30) {
            V3 d = vmul(p, 1.0/r);
            double loops = fbm(vadd(vmul(d, 10.0), v3(0, g_time*0.05, 0)), 4);
            double band  = smoothstep(0.56, 0.76, loops);
            double h     = exp(-(r - R*1.005)/(R*0.085));
            *emit = vadd(*emit, vmul(v3(1.00, 0.19, 0.13), band*h*0.85*inv));
        }
    }

    /* planetary nebula: hollow shell, ionised zonation, dust on the rim */
    double Nr = nebula_radius(u);
    if (Nr > 0.0) {
        double rn = r/Nr;
        if (rn > 0.10 && rn < 1.20) {
            V3 d = vmul(p, 1.0/r);
            V3 q = vmul(p, 1.0/Nr);              /* 3D position: no radial streaks */
            /* Empty cavity, then a sharp inner rim and a thin outer shell. */
            double cav   = smoothstep(0.14, 0.34, rn);
            double inner = exp(-sq((rn-0.50)/0.065));
            double outer = exp(-sq((rn-0.97)/0.045));
            double eq    = 1.0 - 0.72*sq(d.y);                      /* bipolar   */
            /* turbulent clumps in 3D: dense knots and empty lanes, no radial
               starburst, so the shell reads like gas rather than fireworks */
            double clump = pow(fbm(vmul(q, 9.0), 4), 3.0)*3.6;
            double fil   = 0.05 + clump;
            double rho   = cav*(inner*0.95 + outer*1.00)*eq*fil*0.034;
            double ion   = smoothstep(0.99, 0.50, rn);
            double dust  = smoothstep(0.58, 0.92, fbm(vmul(q, 4.2), 3));
            V3 hot  = v3(0.72, 0.96, 1.00);       /* blue-white, high excitation */
            V3 mid  = v3(0.06, 0.90, 0.74);       /* O III teal                  */
            V3 cool = v3(1.00, 0.14, 0.24);       /* H-alpha crimson             */
            V3 c = vmix(cool, mid, smoothstep(0.02, 0.80, ion));
            c = vmix(c, hot, smoothstep(0.94, 1.0, ion)*0.5);
            *emit = vadd(*emit, vmul(c, rho));
            *ext  = (0.55*rho + 2.4*dust*outer)*(1.0 - 0.55*ion);
        }
    }
}

static double sphere_hit(V3 o, V3 d, double R) {
    double b = vdot(o, d);
    double c = vdot(o, o) - R*R;
    double disc = b*b - c;
    if (disc < 0) return -1.0;
    double q = sqrt(disc);
    double t0 = -b-q, t1 = -b+q;
    if (t1 < 0) return -1.0;
    return t0 > 0 ? t0 : 0.0;
}

/* Both crossings. A camera outside the sphere enters at t0 and leaves at t1;
   marching to the radius instead of the exit point cut the volume short. */
static int sphere_span(V3 o, V3 d, double R, double *t0, double *t1) {
    double b = vdot(o, d);
    double c = vdot(o, o) - R*R;
    double disc = b*b - c;
    if (disc < 0) return 0;
    double q = sqrt(disc);
    *t0 = -b-q; *t1 = -b+q;
    if (*t1 < 0) return 0;
    if (*t0 < 0) *t0 = 0;
    return 1;
}

static void shade(double px, double py, double u, const Camera *cam,
                  const State *s, V3 *out) {
    V3 d = vnorm(vadd(cam->fwd, vadd(vmul(cam->right, px*cam->fov),
                                    vmul(cam->up,    py*cam->fov))));
    V3 o = cam->pos;

    double Nr    = nebula_radius(u);
    double th    = sphere_hit(o, d, s->R);
    double bound = fmax(s->R*4.5, Nr*1.16);
    if (bound < 2.0) bound = 2.0;

    int solid = th > 0;
    double t_in, t_out;
    if (!sphere_span(o, d, bound, &t_in, &t_out)) { *out = v3(0,0,0); return; }
    if (solid && th < t_out) t_out = th;
    if (solid && t_in > th) t_in = th;

    double span = t_out - t_in;
    if (span < 1e-6) { *out = v3(0,0,0); return; }

    V3 col = v3(0,0,0);
    double trans = 1.0;
    /* the disk blocks everything behind it, so rays landing on the surface
       only need the thin corona in front: a third of the samples */
    const int STEPS = solid ? 26 : 72;
    double jit = h01((uint32_t)(px*7919.0) ^ (uint32_t)(py*104729.0) ^ (uint32_t)(u*1e6));

    for (int i = 0; i < STEPS; i++) {
        double t  = t_in + span*((i+jit)/STEPS);
        double dt = span/STEPS;
        V3 p = vadd(o, vmul(d, t));
        V3 em; double ext;
        volume_sample(p, s, u, &em, &ext);
        if (em.x > 0 || em.y > 0 || em.z > 0 || ext > 0) {
            col = vadd(col, vmul(em, trans*dt));
            trans *= exp(-ext*dt);
        }
        if (trans < 0.004) { trans = 0; break; }
    }

    if (solid) {
        V3 n = vnorm(vadd(o, vmul(d, th)));
        V3 base = photosphere(n, s, u);
        double mu = clamp(-vdot(n, d), 0.0, 1.0);
        /* Eddington limb darkening. Blue darkens hardest, so the limb turns
           red and orange for the same reason a sunset does. */
        const double u1[3] = {0.42, 0.54, 0.70}, u2[3] = {0.14, 0.18, 0.24};
        double k[3] = {base.x, base.y, base.z};
        for (int c = 0; c < 3; c++)
            k[c] *= 1.0 - u1[c]*(1.0-mu) - u2[c]*sq(1.0-mu);
        col = vadd(vmul(col, trans), vmul(v3(k[0],k[1],k[2]), trans));
    }

    *out = col;
}

/* --------------------------------------------------------------- tonemap --- */

static float *fb;
static Camera *cam_tab;
static State  *st_tab;

static inline double aces(double x) {
    x *= 0.72;
    return clamp((x*(2.51*x+0.03))/(x*(2.43*x+0.59)+0.14), 0.0, 1.0);
}

static void gauss_h(float *src, int w, int h, int radius) {
    static float *row, *ker;
    static int lastr = -1;
    if (!row) row = malloc(sizeof(float)*w*3);
    if (lastr != radius) {
        free(ker);
        ker = malloc(sizeof(float)*(radius+1));
        double s2 = 2.0*sq(radius*0.5), sum = 0;
        for (int i = 0; i <= radius; i++) { ker[i] = (float)exp(-sq((double)i)/s2); sum += (i ? 2 : 1)*ker[i]; }
        for (int i = 0; i <= radius; i++) ker[i] = (float)(ker[i]/sum);
        lastr = radius;
    }
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            double acc = 0;
            for (int i = 0; i <= radius; i++) {
                double kv = ker[i];
                if (x-i >= 0)      acc += src[(y*w + x-i)*3]*kv;
                if (i && x+i < w)  acc += src[(y*w + x+i)*3]*kv;
            }
            row[x*3] = (float)acc;
        }
        memcpy(&src[y*w*3], row, sizeof(float)*w*3);
    }
}
static void gauss_v(float *src, int w, int h, int radius) {
    static float *ker;
    static int lastr = -1;
    if (lastr != radius) {
        free(ker);
        ker = malloc(sizeof(float)*(radius+1));
        double s2 = 2.0*sq(radius*0.5), sum = 0;
        for (int i = 0; i <= radius; i++) { ker[i] = (float)exp(-sq((double)i)/s2); sum += (i ? 2 : 1)*ker[i]; }
        for (int i = 0; i <= radius; i++) ker[i] = (float)(ker[i]/sum);
        lastr = radius;
    }
    for (int x = 0; x < w; x++)
        for (int y = 0; y < h; y++) {
            double acc = 0;
            for (int i = 0; i <= radius; i++) {
                double kv = ker[i];
                if (y-i >= 0)      acc += src[((y-i)*w + x)*3]*kv;
                if (i && y+i < h)  acc += src[((y+i)*w + x)*3]*kv;
            }
            src[(y*w+x)*3] = (float)acc;
        }
}

static void tonemap(unsigned char *dst, int frame) {
    enum { BW = (W+3)/4, BH = (H+3)/4 };
    static float down[BW*BH*3];
    for (int y = 0; y < BH; y++)
        for (int x = 0; x < BW; x++) {
            double acc = 0;
            for (int j = 0; j < 4; j++)
                for (int i = 0; i < 4; i++) {
                    int sx = x*4+i, sy = y*4+j;
                    if (sx >= W || sy >= H) continue;
                    const float *p = &fb[(sy*W+sx)*3];
                    double l = 0.2126*p[0] + 0.7152*p[1] + 0.0722*p[2];
                    acc += fmin(fmax(l-0.90, 0.0), 6.0);   /* clamp the hot core */
                }
            down[(y*BW+x)*3+0] = (float)(acc/16);
            down[(y*BW+x)*3+1] = down[(y*BW+x)*3+0];
            down[(y*BW+x)*3+2] = down[(y*BW+x)*3+0];
        }
    gauss_h(down, BW, BH, 7);
    gauss_v(down, BW, BH, 7);
    gauss_h(down, BW, BH, 18);
    gauss_v(down, BW, BH, 18);

    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            const float *p  = &fb[(y*W+x)*3];
            double b = down[((y/4)*BW + x/4)*3];
            double r  = p[0] + b*0.90;
            double g  = p[1] + b*0.82;
            double bb = p[2] + b*1.10;
            double dx = (x - W*0.5)/(W*0.5), dy = (y - H*0.5)/(H*0.5);
            double vig = 1.0 - 0.20*(dx*dx + dy*dy);
            r *= vig; g *= vig; bb *= vig;
            r  = pow(aces(r),  1.0/2.2);
            g  = pow(aces(g),  1.0/2.2);
            bb = pow(aces(bb), 1.0/2.2);
            double gr = (h01((uint32_t)(x*73856093) ^ (uint32_t)(y*19349663) ^ (uint32_t)(frame*2654435761U)) - 0.5)*0.012;
            unsigned char *q = dst + (y*W+x)*4;
            q[0] = (unsigned char)(clamp(bb+gr,0,1)*255.0 + 0.5);
            q[1] = (unsigned char)(clamp(g +gr,0,1)*255.0 + 0.5);
            q[2] = (unsigned char)(clamp(r +gr,0,1)*255.0 + 0.5);
            q[3] = 255;
        }
    }
}

/* ---------------------------------------------------------------- engine --- */

static unsigned char *pixels;
static pthread_mutex_t enc_lock = PTHREAD_MUTEX_INITIALIZER;
static int next_frame = 0, done_frames = 0, total_frames = NFRAMES;

/* Does this ray land on the disk? Cheap: one sphere test, no march. */
static int solid_at(double px, double py, const Camera *cam, const State *s) {
    V3 d = vnorm(vadd(cam->fwd, vadd(vmul(cam->right, px*cam->fov),
                                    vmul(cam->up,    py*cam->fov))));
    return sphere_hit(cam->pos, d, s->R) > 0;
}

/* Cool stars read as washed-out tan once the highlight roll-off is applied.
   Pulling chroma away from luminance restores what the eye expects from a
   red giant without dimming it into mud. */
static V3 grade(V3 c, const State *s) {
    double sat = 1.0 + 0.55*smoothstep(6000.0, 3400.0, s->T);
    double l = 0.2126*c.x + 0.7152*c.y + 0.0722*c.z;
    return v3(fmax(0.0, l+(c.x-l)*sat),
              fmax(0.0, l+(c.y-l)*sat),
              fmax(0.0, l+(c.z-l)*sat));
}

static void *worker(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&enc_lock);
        if (next_frame >= total_frames) { pthread_mutex_unlock(&enc_lock); return NULL; }
        int f = next_frame++;
        pthread_mutex_unlock(&enc_lock);

        double u = (double)f/(NFRAMES-1);
        g_time = u*40.0;
        const Camera *cam = &cam_tab[f];
        const State  *s   = &st_tab[f];
        double ex = s->exp;

        double dx = 1.0/W, dy = 1.0/H;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                double px = (2.0*x/W - 1.0)*(double)W/H;
                double py = 1.0 - 2.0*y/H;
                V3 c;
                shade(px, py, u, cam, s, &c);
                /* the limb is where the disk meets space: four extra samples
                   on the handful of pixels that straddle it, nothing else */
                int here = solid_at(px, py, cam, s);
                if (here != solid_at(px+dx, py, cam, s) ||
                    here != solid_at(px-dx, py, cam, s) ||
                    here != solid_at(px, py+dy, cam, s) ||
                    here != solid_at(px, py-dy, cam, s)) {
                    V3 acc = v3(c.x, c.y, c.z);
                    const double ox[4] = {-0.375, 0.375, -0.375, 0.375};
                    const double oy[4] = {-0.375, -0.375, 0.375, 0.375};
                    for (int k = 0; k < 4; k++) {
                        V3 s2;
                        shade(px + ox[k]*dx*2.0, py + oy[k]*dy*2.0, u, cam, s, &s2);
                        acc = vadd(acc, s2);
                    }
                    c = vmul(acc, 0.2);
                }
                c = grade(vmul(c, ex), s);
                float *q = &fb[(y*W+x)*3];
                q[0] = (float)c.x;
                q[1] = (float)c.y;
                q[2] = (float)c.z;
            }

        pthread_mutex_lock(&enc_lock);
        tonemap(pixels, f);
        push_video(pixels, f);
        done_frames++;
        if ((done_frames % 25) == 0 || done_frames == total_frames)
            fprintf(stderr, "frame %d/%d  u=%.3f  R=%.2f T=%.0f\n",
                    done_frames, total_frames, u, s->R, s->T);
        pthread_mutex_unlock(&enc_lock);
    }
}

/* Probe mode: render stills at chosen points in the timeline as PPM. */
static int render_still(double u, const char *path) {
    Camera cam = camera_at(u);
    State  s   = state_at(u);
    g_time = u*40.0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            double px = (2.0*x/W - 1.0)*(double)W/H;
            double py = 1.0 - 2.0*y/H;
            V3 c;
            shade(px, py, u, &cam, &s, &c);
            c = grade(vmul(c, s.exp), &s);
            float *q = &fb[(y*W+x)*3];
            q[0] = (float)c.x; q[1] = (float)c.y; q[2] = (float)c.z;
        }
    tonemap(pixels, (int)(u*NFRAMES));
    FILE *f = fopen(path, "wb");
    if (!f) return 2;
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (int i = 0; i < W*H; i++) {
        fputc(pixels[i*4+2], f); fputc(pixels[i*4+1], f); fputc(pixels[i*4], f);
    }
    fclose(f);
    fprintf(stderr, "still u=%.3f R=%.2f T=%.0f Nr=%.1f -> %s\n", u, s.R, s.T, nebula_radius(u), path);
    return 0;
}

int main(int argc, char **argv) {
    /* frames [f0, f1) of the global timeline; a chunk can be rendered on its
       own machine and the bitstreams concatenated later */
    int f0 = 0, f1 = NFRAMES;
    if (argc > 1) f0 = atoi(argv[1]);
    if (argc > 2) f1 = atoi(argv[2]);
    if (f1 > NFRAMES) f1 = NFRAMES;
    if (f0 < 0) f0 = 0;
    if (f0 > f1) f0 = f1;
    total_frames = f1;
    next_frame = f0;

    build_blackbody();
    cam_tab = malloc(sizeof(Camera)*NFRAMES);
    st_tab  = malloc(sizeof(State)*NFRAMES);
    if (!cam_tab || !st_tab) return 2;
    for (int f = 0; f < NFRAMES; f++) {
        double u = (double)f/(NFRAMES-1);
        cam_tab[f] = camera_at(u);
        st_tab[f]  = state_at(u);
    }

    fb = malloc(sizeof(float)*(size_t)W*H*3);
    pixels = malloc((size_t)W*H*4);
    if (!fb || !pixels) { fprintf(stderr, "oom\n"); return 2; }

    const char *stills = getenv("STILLS");
    if (stills && *stills) {
        char buf[4096], *save = NULL;
        snprintf(buf, sizeof buf, "%s", stills);
        int n = 0;
        for (char *tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
            char name[64];
            snprintf(name, sizeof name, "still-%02d.ppm", n++);
            if (render_still(atof(tok), name)) return 3;
        }
        fprintf(stderr, "%d stills\n", n);
        return 0;
    }

    init_video();

    int nth = NTHREADS;
    if (argc > 3) nth = atoi(argv[3]);
    if (nth < 1) nth = 1;
    if (nth > 64) nth = 64;
    pthread_t th[64];
    for (int i = 0; i < nth; i++) pthread_create(&th[i], NULL, worker, NULL);
    for (int i = 0; i < nth; i++) pthread_join(th[i], NULL);

    end_video();
    fprintf(stderr, "done: %d frames\n", done_frames);
    return 0;
}
