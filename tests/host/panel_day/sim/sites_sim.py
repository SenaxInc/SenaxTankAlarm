"""Healthy sites in mixed weather: nothing should be said of any of them. 72 fortnights: two
seasons, four loads that a 70 W panel carries, three starting charges and three runs of weather
with overcast days, each also with the controller's low-voltage disconnect.

    python3 sites_sim.py
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rules_sim as rs

WEATHER = ['cbgcdhbcpgcbdc', 'gdcchbgdcpbcgh', 'bpdgccdhgbcpcd']
said_any = 0
count = 0
for season_name, season in (('winter', rs.W), ('summer', rs.S)):
    for load in (0.1, 0.2, 0.4, 0.6):
        for soc0 in (0.9, 0.6, 0.3):
            for n, weather in enumerate(WEATHER):
                kw = dict(season=season, weather=weather, soc0=soc0, load_a=load, seed=n + 1, lvd_soc=0.05)
                days, trail, r, _ = rs.run(('site', 70, None, kw))
                count += 1
                if any(trail):
                    said_any += 1
                    print('%s load %.1f A from %d%% weather %s: said %s (best %.1f W, %d working, %d took all)' % (
                        season_name, load, soc0 * 100, weather, ''.join(str(t) for t in trail), r['best'] / 10.0,
                        r['work_days'], r['small_days']))
print('%d healthy sites, something said of %d' % (count, said_any))
