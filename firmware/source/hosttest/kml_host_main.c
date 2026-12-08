#include <stdio.h>
#include "../main/kml.h"
int main(int argc, char **argv)
{
    if (argc != 3) { fprintf(stderr, "usage: %s in.csv out.kml\n", argv[0]); return 2; }
    kml_stats_t st;
    int rc = kml_convert(argv[1], argv[2], &st);
    printf("rc=%d total=%d track=%d max_alt=%.1f max_spd=%.1f start=%s %s end=%s %s\n",
           rc, st.total_points, st.track_points, (double)st.max_alt_m,
           (double)st.max_speed_kmh, st.start_date, st.start_time,
           st.end_date, st.end_time);
    printf("used_clean=%d jitter=%d spikes=%d gated=%d despin=%d spin=%d->%d frozen=%d\n",
           st.used_clean, st.clean_jitter, st.clean_spikes, st.clean_gated,
           st.clean_despin, st.clean_spin_before, st.clean_spin_after,
           st.clean_frozen_runs);
    return rc;
}
