"""Render Phase 2's predeclared primary contrast for every cell."""
import argparse
import json
from pathlib import Path

import matplotlib.pyplot as plt
from matplotlib.colors import TwoSlopeNorm
import numpy as np


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('summary',type=Path)
    ap.add_argument('--output',type=Path,required=True)
    args=ap.parse_args()
    args.output.mkdir(parents=True,exist_ok=True)
    cells=json.loads(args.summary.read_text())['cells']
    regimes=('stationary','gpu_slowdown','alternating')
    labels=('Stationary','GPU slowdown','Alternating drift')
    configs=('1 CPU / 1 GPU','4 CPU / 1 GPU','1 CPU / 4 GPU','2 CPU / 2 GPU')
    workloads=('CPU-favored','GPU-favored','Transfer-heavy','Mixed','Bursty mixed')
    fig, axes=plt.subplots(1,3,figsize=(14,5.2),sharey=True)
    norm=TwoSlopeNorm(vmin=-4,vcenter=0,vmax=4)
    for ax,regime,title in zip(axes,regimes,labels):
        grid=np.full((4,5),np.nan)
        star=np.zeros((4,5),dtype=bool)
        for c in cells:
            if c['regime']!=regime:
                continue
            stat=c['contrasts']['confidence_minus_adaptive']['p95_us']['pct']
            i,j=c['config'],c['workload']
            grid[i,j]=stat['mean']
            star[i,j]=stat['high95']<0 or stat['low95']>0
        assert np.isfinite(grid).all() and np.abs(grid).max()<=4
        image=ax.imshow(grid,norm=norm,cmap='RdBu_r',aspect='equal')
        ax.set_title(title,fontsize=13,fontweight='bold',pad=10)
        ax.set_xticks(range(5),workloads,rotation=37,ha='right',rotation_mode='anchor',fontsize=9)
        ax.set_yticks(range(4),configs,fontsize=10)
        for i,j in np.ndindex(grid.shape):
            val=grid[i,j]
            ax.text(j,i,f'{val:+.2f}'+('*' if star[i,j] else ''),ha='center',va='center',
                    fontsize=9,color='white' if abs(val)>2.45 else '#17212b')
        ax.tick_params(length=0)
        for spine in ax.spines.values():
            spine.set_visible(False)
    fig.subplots_adjust(left=.125,right=.915,bottom=.31,top=.83,wspace=.17)
    cax=fig.add_axes([.935,.37,.013,.40])
    fig.colorbar(image,cax=cax,label='Mean paired P95 change (%)')
    fig.suptitle('Confidence-aware vs. ordinary adaptive EFT',fontweight='bold',fontsize=16,y=.97)
    fig.text(.125,.095,'Negative favors confidence-aware EFT. * Marginal 95% interval excludes zero; not adjusted for multiple comparisons.',
             fontsize=9)
    fig.text(.125,.055,'Synthetic service times • 30 matched seeds per cell • 10,000 jobs per trace',fontsize=9,color='#445566')
    for suffix in ('png','pdf'):
        fig.savefig(args.output/f'phase2-confidence-vs-adaptive.{suffix}',dpi=180,bbox_inches='tight')


if __name__=='__main__':
    main()
