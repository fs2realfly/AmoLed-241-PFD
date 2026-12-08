#include "kml_clean.h"
#include <math.h>
#include <string.h>

#define KC_PI 3.14159265358979323846
/* tunables (same values as the reference Python) */
#define KC_DEADBAND_M   4.0    /* stay-point compression radius      */
#define KC_KEEP_SEC     10.0   /* sparse time anchor during stops    */
#define KC_SPIKE_RATIO  2.5    /* (AB+BC)/AC detour threshold        */
#define KC_SPIKE_AC_M   40.0
#define KC_SIG_H        3.0    /* GPS horizontal sigma, m            */
#define KC_SIG_V        6.0
#define KC_SA_H         2.0    /* process noise accel, m/s^2         */
#define KC_SA_V         1.0
#define KC_GATE2        30.0   /* innovation Mahalanobis^2 gate      */
#define KC_ZUPT_RUN_S   3.0    /* frozen >= this long -> ZUPT        */
#define KC_SPIN_V       3.0    /* m/s: below this heading is noise   */
#define KC_SPIN_DEG     60.0

static void *(*s_alloc)(size_t) = malloc;
static void (*s_free)(void *) = free;
void kc_set_allocator(void *(*a)(size_t), void (*f)(void *))
{
    s_alloc = a ? a : malloc;
    s_free = f ? f : free;
}

typedef struct { double e, n, u; } enu_t;

static double lat0, lon0, alt0, phi_, Mrad, Nrad;
static enu_t to_enu(const kc_point_t *p)
{
    enu_t r;
    r.e = (p->lon - lon0) * (KC_PI / 180.0) * Nrad * cos(phi_);
    r.n = (p->lat - lat0) * (KC_PI / 180.0) * Mrad;
    r.u = p->alt - alt0;
    return r;
}
static kc_point_t to_geo(const enu_t *x)
{
    kc_point_t p;
    p.lon = lon0 + (x->e / (Nrad * cos(phi_))) * (180.0 / KC_PI);
    p.lat = lat0 + (x->n / Mrad) * (180.0 / KC_PI);
    p.alt = alt0 + x->u;
    return p;
}
static double dist3d(const enu_t *a, const enu_t *b)
{
    double dx = a->e - b->e, dy = a->n - b->n, dz = a->u - b->u;
    return sqrt(dx * dx + dy * dy + dz * dz);
}
static double turn_deg(double ax, double ay, double bx, double by,
                       double n1, double n2)
{
    double c = (ax * bx + ay * by) / (n1 * n2);
    if (c < -1) c = -1;
    if (c > 1) c = 1;
    return acos(c) * 180.0 / KC_PI;
}
static int spin_count(const enu_t *s, const double *dt, int n)
{
    int cnt = 0, i;
    for (i = 1; i + 1 < n; i++) {
        double ax = s[i].e - s[i-1].e, ay = s[i].n - s[i-1].n;
        double bx = s[i+1].e - s[i].e, by = s[i+1].n - s[i].n;
        double n1 = sqrt(ax*ax + ay*ay), n2 = sqrt(bx*bx + by*by);
        if (dt[i-1] <= 0 || n1 / dt[i-1] >= KC_SPIN_V) continue;
        if (n1 < 0.3 || n2 < 0.3) continue;
        if (turn_deg(ax, ay, bx, by, n1, n2) > KC_SPIN_DEG) cnt++;
    }
    return cnt;
}
/* solve 3x3 A x = b (Gaussian elimination, partial pivot) */
static int solve3(const double A[3][3], const double b[3], double x[3])
{
    double a[3][4]; int i, j, k;
    for (i = 0; i < 3; i++) {
        for (j = 0; j < 3; j++) a[i][j] = A[i][j];
        a[i][3] = b[i];
    }
    for (k = 0; k < 3; k++) {
        int piv = k;
        for (i = k + 1; i < 3; i++)
            if (fabs(a[i][k]) > fabs(a[piv][k])) piv = i;
        if (fabs(a[piv][k]) < 1e-12) return -1;
        if (piv != k)
            for (j = k; j < 4; j++) {
                double t = a[k][j]; a[k][j] = a[piv][j]; a[piv][j] = t;
            }
        for (i = k + 1; i < 3; i++) {
            double f = a[i][k] / a[k][k];
            for (j = k; j < 4; j++) a[i][j] -= f * a[k][j];
        }
    }
    for (i = 2; i >= 0; i--) {
        double s = a[i][3];
        for (j = i + 1; j < 3; j++) s -= a[i][j] * x[j];
        x[i] = s / a[i][i];
    }
    return 0;
}

int kc_clean_runs(kc_point_t *pts, const uint32_t *runs, int m,
                  double sample_hz, kc_report_t *rep)
{
    enu_t *E; int *keep; double *dtc;
    int i, k, nk, no;
    memset(rep, 0, sizeof *rep);
    if (m < 3) return m;
    for (i = 0; i < m; i++)
        if (runs[i] / sample_hz >= 10.0) {
            rep->frozen_runs++;
            rep->frozen_samples += (long)runs[i] - 1;
        }
    lat0 = pts[0].lat; lon0 = pts[0].lon; alt0 = pts[0].alt;
    phi_ = lat0 * KC_PI / 180.0;
    { double e2 = 0.00669437999014, s = sin(phi_);
      Mrad = 6378137.0 * (1 - e2) / pow(1 - e2 * s * s, 1.5);
      Nrad = 6378137.0 / sqrt(1 - e2 * s * s); }
    E = s_alloc(sizeof(enu_t) * m);
    keep = s_alloc(sizeof(int) * m);
    dtc = s_alloc(sizeof(double) * m);
    if (!E || !keep || !dtc) {
        if (E) s_free(E);
        if (keep) s_free(keep);
        if (dtc) s_free(dtc);
        return -1;
    }
    for (i = 0; i < m; i++) E[i] = to_enu(&pts[i]);
    for (i = 1; i < m; i++)
        dtc[i-1] = (runs[i] + runs[i-1]) / 2.0 / sample_hz;
    rep->spin_before = spin_count(E, dtc, m);

    /* stay-point compression */
    nk = 0;
    { double tacc = 0;
      keep[nk++] = 0;
      for (i = 1; i < m; i++) {
          tacc += runs[i] / sample_hz;
          if (dist3d(&E[i], &E[keep[nk-1]]) >= KC_DEADBAND_M ||
              tacc >= KC_KEEP_SEC) {
              keep[nk++] = i; tacc = 0;
          }
      }
      if (keep[nk-1] != m - 1) keep[nk++] = m - 1;
    }
    rep->jitter_removed = m - nk;
    /* spike removal */
    for (;;) {
        int hit = -1;
        for (k = 1; k + 1 < nk; k++) {
            enu_t *a = &E[keep[k-1]], *b = &E[keep[k]], *c = &E[keep[k+1]];
            double dac = dist3d(a, c);
            if (dac > 0.5 &&
                (dist3d(a, b) + dist3d(b, c)) / dac > KC_SPIKE_RATIO &&
                dac < KC_SPIKE_AC_M) { hit = k; break; }
        }
        if (hit < 0) break;
        memmove(&keep[hit], &keep[hit+1], sizeof(int) * (nk - hit - 1));
        nk--; rep->spikes_removed++;
    }
    /* compact the surviving fixes to the front of E / pts and
     * build the per-step dt array in dtc[0..nk-2] */
    { int prev = 0;
      for (k = 0; k < nk; k++) {
          E[k] = E[keep[k]];
          if (k > 0) {
              long s = 0; int j;
              for (j = prev; j <= keep[k]; j++) s += (long)runs[j];
              dtc[k-1] = s / sample_hz -
                         (runs[prev] + runs[keep[k]]) / 2.0 / sample_hz;
              if (dtc[k-1] < 0.2) dtc[k-1] = 0.2;
          }
          prev = keep[k];
      }
    }
    /* NOTE: pts[] is rewritten by the EKF below; the measurement
     * for step k is E[k] (the compacted raw fix), converted back
     * to geodetic - the round trip is exact to ~1e-12 deg. */

    /* EKF: state [E,N,U,vE,vN,vU], CV model, white-noise accel */
    { double x[6] = {0,0,0,0,0,0}, P[6][6] = {{0}};
      double slat = KC_SIG_H * 180.0 / (KC_PI * Mrad);
      double slon = KC_SIG_H * 180.0 / (KC_PI * Nrad * cos(phi_));
      double Rm[3] = {slat*slat, slon*slon, KC_SIG_V*KC_SIG_V};
      double H[3][6] = {{0}};
      H[0][1] = 180.0 / (KC_PI * Mrad);
      H[1][0] = 180.0 / (KC_PI * Nrad * cos(phi_));
      H[2][2] = 1.0;
      x[0] = E[0].e; x[1] = E[0].n; x[2] = E[0].u;
      P[0][0] = 9; P[1][1] = 9; P[2][2] = 36;
      P[3][3] = 25; P[4][4] = 25; P[5][5] = 9;
      pts[0] = to_geo(&E[0]);
      no = 1;
      for (k = 1; k < nk; k++) {
          double dt = dtc[k-1];
          double F[6][6] = {{0}}, Q[6][6] = {{0}};
          int a, b2, j;
          for (a = 0; a < 6; a++) F[a][a] = 1;
          F[0][3] = F[1][4] = F[2][5] = dt;
          { static const double SA[3] = {KC_SA_H, KC_SA_H, KC_SA_V};
            for (a = 0; a < 3; a++) {
                double sa = SA[a], d2 = dt * dt;
                Q[a][a] = sa * sa * d2 * d2 / 4;
                Q[a][a+3] = Q[a+3][a] = sa * sa * d2 * dt / 2;
                Q[a+3][a+3] = sa * sa * d2;
            } }
          { double xn[6] = {0,0,0,0,0,0}, FP[6][6], Pn[6][6];
            for (a = 0; a < 6; a++)
                for (b2 = 0; b2 < 6; b2++) xn[a] += F[a][b2] * x[b2];
            memcpy(x, xn, sizeof x);
            for (a = 0; a < 6; a++)
                for (b2 = 0; b2 < 6; b2++) {
                    double s = 0;
                    for (j = 0; j < 6; j++) s += F[a][j] * P[j][b2];
                    FP[a][b2] = s;
                }
            for (a = 0; a < 6; a++)
                for (b2 = 0; b2 < 6; b2++) {
                    double s = Q[a][b2];
                    for (j = 0; j < 6; j++) s += FP[a][j] * F[b2][j];
                    Pn[a][b2] = s;
                }
            memcpy(P, Pn, sizeof P); }
          /* ZUPT: this fix was held frozen >= 3 s - the platform
           * is stopped, so pin horizontal velocity to zero. */
          if (runs[keep[k]] / sample_hz >= KC_ZUPT_RUN_S) {
              double Sv[2][2], det;
              for (a = 0; a < 2; a++)
                  for (b2 = 0; b2 < 2; b2++)
                      Sv[a][b2] = P[a+3][b2+3] + (a == b2 ? 0.09 : 0);
              det = Sv[0][0] * Sv[1][1] - Sv[0][1] * Sv[1][0];
              if (fabs(det) > 1e-12) {
                  double Si[2][2] = {{ Sv[1][1] / det, -Sv[0][1] / det },
                                     { -Sv[1][0] / det, Sv[0][0] / det }};
                  double Kv[6][2], IKH[6][6], T1[6][6];
                  for (a = 0; a < 6; a++)
                      for (b2 = 0; b2 < 2; b2++)
                          Kv[a][b2] = P[a][3] * Si[0][b2] + P[a][4] * Si[1][b2];
                  for (a = 0; a < 6; a++)
                      x[a] += Kv[a][0] * -x[3] + Kv[a][1] * -x[4];
                  for (a = 0; a < 6; a++)
                      for (b2 = 0; b2 < 6; b2++)
                          IKH[a][b2] = (a == b2 ? 1 : 0);
                  for (a = 0; a < 6; a++) {
                      IKH[a][3] -= Kv[a][0];
                      IKH[a][4] -= Kv[a][1];
                  }
                  for (a = 0; a < 6; a++)
                      for (b2 = 0; b2 < 6; b2++) {
                          double s = 0;
                          for (j = 0; j < 6; j++) s += IKH[a][j] * P[j][b2];
                          T1[a][b2] = s;
                      }
                  for (a = 0; a < 6; a++)
                      for (b2 = 0; b2 < 6; b2++) {
                          double s = 0;
                          for (j = 0; j < 6; j++) s += T1[a][j] * IKH[b2][j];
                          P[a][b2] = s + (Kv[a][0] * Kv[b2][0] +
                                          Kv[a][1] * Kv[b2][1]) * 0.09;
                      }
              }
          }
          /* measurement update with innovation gate */
          { kc_point_t z = to_geo(&E[k]);
            kc_point_t g = to_geo((const enu_t *)x);
            double zz[3] = {z.lat, z.lon, z.alt};
            double pr[3] = {g.lat, g.lon, g.alt};
            double innov[3], S[3][3], PHt[6][3], y[3];
            int a, b2, j;
            for (a = 0; a < 3; a++) innov[a] = zz[a] - pr[a];
            for (a = 0; a < 6; a++)
                for (b2 = 0; b2 < 3; b2++) {
                    PHt[a][b2] = 0;
                    for (j = 0; j < 6; j++) PHt[a][b2] += P[a][j] * H[b2][j];
                }
            for (a = 0; a < 3; a++)
                for (b2 = 0; b2 < 3; b2++) {
                    S[a][b2] = (a == b2 ? Rm[a] : 0);
                    for (j = 0; j < 6; j++) S[a][b2] += H[a][j] * PHt[j][b2];
                }
            if (solve3((const double (*)[3])S, innov, y) == 0) {
                double d2 = innov[0]*y[0] + innov[1]*y[1] + innov[2]*y[2];
                if (d2 > KC_GATE2) {
                    rep->gated++;
                } else {
                    double Kg[6][3], IKH[6][6], T1[6][6], Pn[6][6];
                    /* K = PHt * S^-1, via per-row solves of S^T */
                    for (a = 0; a < 6; a++) {
                        double St[3][3], bb[3], xx[3];
                        for (b2 = 0; b2 < 3; b2++) {
                            bb[b2] = PHt[a][b2];
                            for (j = 0; j < 3; j++) St[b2][j] = S[j][b2];
                        }
                        if (solve3((const double (*)[3])St, bb, xx) == 0)
                            for (b2 = 0; b2 < 3; b2++) Kg[a][b2] = xx[b2];
                        else
                            for (b2 = 0; b2 < 3; b2++) Kg[a][b2] = 0;
                    }
                    for (a = 0; a < 6; a++)
                        x[a] += Kg[a][0]*innov[0] + Kg[a][1]*innov[1] +
                                Kg[a][2]*innov[2];
                    for (a = 0; a < 6; a++)
                        for (b2 = 0; b2 < 6; b2++)
                            IKH[a][b2] = (a == b2 ? 1 : 0);
                    for (a = 0; a < 6; a++)
                        for (b2 = 0; b2 < 6; b2++) {
                            double s = 0;
                            for (j = 0; j < 3; j++) s += Kg[a][j] * H[j][b2];
                            IKH[a][b2] -= s;
                        }
                    for (a = 0; a < 6; a++)
                        for (b2 = 0; b2 < 6; b2++) {
                            double s = 0;
                            for (j = 0; j < 6; j++) s += IKH[a][j] * P[j][b2];
                            T1[a][b2] = s;
                        }
                    for (a = 0; a < 6; a++)
                        for (b2 = 0; b2 < 6; b2++) {
                            double s = 0;
                            for (j = 0; j < 6; j++) s += T1[a][j] * IKH[b2][j];
                            Pn[a][b2] = s;
                        }
                    for (a = 0; a < 6; a++)
                        for (b2 = 0; b2 < 6; b2++) {
                            double s = Pn[a][b2];
                            for (j = 0; j < 3; j++)
                                s += Kg[a][j] * Rm[j] * Kg[b2][j];
                            P[a][b2] = s;
                        }
                }
            }
          }
          { enu_t e = {x[0], x[1], x[2]};
            pts[no++] = to_geo(&e); }
      }
    }
    /* de-spin: drop interior points whose turn angle exceeds
     * 60 deg while both neighbouring segments are < 3 m/s */
    { int a;
      for (a = 0; a < no; a++) E[a] = to_enu(&pts[a]);
      for (;;) {
          int hit = -1;
          for (a = 1; a + 1 < no; a++) {
              double ax = E[a].e - E[a-1].e, ay = E[a].n - E[a-1].n;
              double bx = E[a+1].e - E[a].e, by = E[a+1].n - E[a].n;
              double n1 = sqrt(ax*ax + ay*ay), n2 = sqrt(bx*bx + by*by);
              if (n1 < 0.3 || n2 < 0.3) continue;
              if (n1 / dtc[a-1] >= KC_SPIN_V || n2 / dtc[a] >= KC_SPIN_V)
                  continue;
              if (turn_deg(ax, ay, bx, by, n1, n2) > KC_SPIN_DEG) {
                  hit = a; break;
              }
          }
          if (hit < 0) break;
          dtc[hit-1] += dtc[hit];
          memmove(&dtc[hit], &dtc[hit+1], sizeof(double) * (no - hit - 1));
          memmove(&E[hit], &E[hit+1], sizeof(enu_t) * (no - hit - 1));
          memmove(&pts[hit], &pts[hit+1], sizeof(kc_point_t) * (no - hit - 1));
          no--; rep->despin_removed++;
      }
      rep->spin_after = spin_count(E, dtc, no);
    }
    s_free(E); s_free(keep); s_free(dtc);
    return no;
}

int kc_clean_ekf(const kc_point_t *raw, int n, double sample_hz,
                 kc_point_t *out, kc_report_t *rep)
{
    kc_point_t *pts; uint32_t *runs; int m = 0, i, ret;
    memset(rep, 0, sizeof *rep);
    pts = s_alloc(sizeof(kc_point_t) * (n > 0 ? n : 1));
    runs = s_alloc(sizeof(uint32_t) * (n > 0 ? n : 1));
    if (!pts || !runs) {
        if (pts) s_free(pts);
        if (runs) s_free(runs);
        return -1;
    }
    for (i = 0; i < n; i++) {
        const kc_point_t *p = &raw[i];
        if ((p->lon == 0 && p->lat == 0) || p->lon < -180 || p->lon > 180 ||
            p->lat < -90 || p->lat > 90 || p->alt <= -500 || p->alt >= 10000) {
            rep->dropped_invalid++; continue;
        }
        if (m > 0 && p->lat == pts[m-1].lat && p->lon == pts[m-1].lon &&
            p->alt == pts[m-1].alt)
            runs[m-1]++;
        else { pts[m] = *p; runs[m] = 1; m++; }
    }
    { kc_report_t core;
      ret = kc_clean_runs(pts, runs, m, sample_hz, &core);
      if (ret >= 0) {
          core.dropped_invalid = rep->dropped_invalid;
          *rep = core;
          memcpy(out, pts, sizeof(kc_point_t) * ret);
      }
    }
    s_free(pts); s_free(runs);
    return ret;
}
