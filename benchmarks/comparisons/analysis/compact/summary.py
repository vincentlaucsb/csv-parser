import csv,statistics as st,sys
runs=list(csv.DictReader(open(sys.argv[1] if len(sys.argv)>1 else 'results/runs.csv')))
for dataset,workers in dict.fromkeys((r['dataset'],r['workers']) for r in runs):
    by={}
    for r in runs:
        if (dataset,workers)==(r['dataset'],r['workers']) and int(r['round']):
            by.setdefault(int(r['round']),{})[r['mode']]=r
    if len(by)!=8 or not all(len(x)==4 for x in by.values()): continue
    print(dataset,workers)
    for mode in 'MFPB':
        rate,rss,vm=[st.median(float(g[mode][a]) for g in by.values()) for a in ['MBps','RSS_KiB','VmPeak_KiB']]
        print('%s %6.1f MB/s, RSS %5.1f MiB, virtual %6.1f MiB'%(mode,rate,rss/1024,vm/1024))
    for a,b in ['MF','MP','MB','FB','PB']:
        ds=[100*(float(g[a]['seconds'])/float(g[b]['seconds'])-1) for g in by.values()]
        early=[float(g[a]['position'])<float(g[b]['position']) for g in by.values()]
        split=[st.median(d for d,v in zip(ds,early) if v==sense) for sense in [True,False]]
        print('%s over %s %+.1f%% %d/8 wins, by order %+.1f%% %+.1f%%'%(b,a,st.median(ds),sum(x>0 for x in ds),*split))
