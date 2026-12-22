"""Generate Phase 1B figures from the validated summary (requires Matplotlib)."""
import argparse
import json
from pathlib import Path

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('summary', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    import numpy as np
    from matplotlib.colors import TwoSlopeNorm
    summary = json.loads(args.summary.read_text())
    if summary['mode'] != 'simulated' or len(summary['cells']) != 60:
        raise ValueError('expected validated full simulation summary')
    args.output.mkdir(parents=True, exist_ok=True)

    cells = {(c['config'],c['n'],c['workload']):c for c in summary['cells']}
    configs = ['1 CPU / 1 GPU','4 CPU / 1 GPU','1 CPU / 4 GPU','2 CPU / 2 GPU']
    workloads = ['CPU-favored','GPU-favored','Transfer-heavy','Mixed','Bursty mixed']
    plt.rcParams.update({'font.family':'DejaVu Sans','font.size':10,'axes.titlesize':11,
                         'axes.spines.top':False,'axes.spines.right':False,'figure.dpi':160})
    fig, ax = plt.subplots(figsize=(8.6,4.5), layout='constrained')
    vals = np.array([[cells[c,100000,w]['adaptive_minus_static_p95_pct']['mean']
                      for c in range(4)] for w in range(5)])
    lim = max(1, np.max(np.abs(vals)))
    im = ax.imshow(vals,cmap='RdBu_r',norm=TwoSlopeNorm(vmin=-lim,vcenter=0,vmax=lim),aspect='auto')
    ax.set_xticks(range(4),configs)
    ax.set_yticks(range(5),workloads)
    for w in range(5):
        for c in range(4):
            val = vals[w,c]
            ci = cells[c,100000,w]['adaptive_minus_static_p95_pct']
            mark = '*' if ci['low95'] > 0 or ci['high95'] < 0 else ''
            ax.text(c,w,f'{val:+.2f}%{mark}',ha='center',va='center',weight='bold',
                    color='white' if abs(val)>0.62*lim else '#17212d')
    ax.set_title('Adaptive vs. static EFT: change in simulated P95 latency\n'
                 '100,000 jobs per run · 30 matched seeds · negative is better',loc='left',weight='bold',pad=15)
    cb = fig.colorbar(im,ax=ax,shrink=0.85,label='Mean paired change (%)')
    fig.text(0.01,0.01,'* Marginal 95% interval excludes zero; exploratory, not corrected for multiple comparisons.',
             color='#475569',fontsize=8)
    # Reserve footer space rather than overlap axes.
    fig.get_layout_engine().set(rect=(0,0.045,1,0.955))
    for ext in ('png','pdf'):
        fig.savefig(args.output/f'phase1b-adaptive-heatmap.{ext}',bbox_inches='tight')
    plt.close(fig)

    fig, axes = plt.subplots(2,2,figsize=(9,6.8),sharex=True,sharey=True)
    sizes = [1000,10000,100000]
    styles = {'rr':('#64748b','o','--'),'random':('#9333ea','s','--'),
              'least_count':('#0891b2','D','--'),'gpu_first':('#b45309','v',':'),
              'static_eft':('#2563eb','^','-'),'adaptive':('#b91c1c','P','-')}
    labels = {'rr':'Round robin','random':'Random','least_count':'Least count',
              'gpu_first':'GPU first','static_eft':'Static EFT','adaptive':'Adaptive EFT'}
    for c, ax in enumerate(axes.flat):
        for p, (color, marker, ls) in styles.items():
            y = [cells[c,n,3]['policy_means'][p]['p95_us'] for n in sizes]
            ax.plot(sizes,y,marker=marker,ls=ls,color=color,label=labels[p],lw=1.6,ms=5)
        ax.set_xscale('log'); ax.set_yscale('log')
        ax.set_xticks(sizes, ['1k','10k','100k']); ax.grid(which='major',alpha=.25)
        ax.set_title(configs[c],loc='left',weight='bold')
    fig.subplots_adjust(left=.12,right=.98,bottom=.19,top=.875,wspace=.17,hspace=.31)
    fig.supxlabel('Synthetic jobs in trace',y=.105)
    fig.supylabel('Mean per-run P95 latency (µs, log scale)')
    fig.suptitle('Mixed workloads: scaling across four abstract lane configurations',weight='bold')
    handles, labels_out = axes[0,0].get_legend_handles_labels()
    fig.legend(handles,labels_out,loc='lower center',bbox_to_anchor=(.5,.005),ncol=3,frameon=False)
    for ext in ('png','pdf'):
        fig.savefig(args.output/f'phase1b-mixed-scaling.{ext}',bbox_inches='tight')
    plt.close(fig)

if __name__ == '__main__':
    main()
