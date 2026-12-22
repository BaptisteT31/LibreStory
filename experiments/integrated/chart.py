# SPDX-License-Identifier: GPL-3.0-only
"""Render an optional local summary from completed playback logs."""
import csv

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.ticker import MaxNLocator
from live_report import analyze, percentile
from report import root, read


def plot():
    markers=analyze("hour")
    with (root/"hour.csv").open(newline="",encoding="ascii") as f:
        lag={int(r["frame"]): (int(r["sample"])-int(r["target_sample"]))/48
             for r in csv.DictReader(f)}
    colors={"ink":"#15283d","soft":"#516479","line":"#d6dee6",
            "intel":"#176191","nvidia":"#07816b","warning":"#bd4b2d"}
    plt.rcParams.update({"font.family":"DejaVu Sans","font.size":10,
                         "text.color":colors["ink"],"axes.labelcolor":colors["soft"],
                         "xtick.color":colors["soft"],"ytick.color":colors["soft"],
                         "axes.spines.top":False,"axes.spines.right":False,
                         "axes.spines.left":False,"axes.edgecolor":colors["line"]})
    fig=plt.figure(figsize=(12,8),dpi=140)
    fig.text(.073,.944,"LibreStory    /    Windows playback trials",weight="bold",size=20)
    fig.text(.073,.904,"Audio device position at Qt frame swaps    ·    synthetic fixtures    ·    one laptop",
             size=11,color=colors["soft"])
    gpu=fig.add_axes([.09,.61,.855,.20])
    timing=fig.add_axes([.09,.225,.855,.20])
    for ax in (gpu,timing):
        ax.grid(axis="y",color=colors["line"],linewidth=.75)
        ax.set_axisbelow(True)
        ax.tick_params(length=0,pad=7)
    gpu.set_title("Missing 4K frames per minute",loc="left",pad=16,weight="bold")
    for mode,offset in (("intel",-.18),("nvidia",.18)):
        rows=read(f"swaps-{mode}-16-warm-600",18000,False)
        if rows[-1]["frame"]<17970:
            raise ValueError(f"{mode} has not finished")
        seen={int(r["frame"]) for r in rows}
        missing=[sum(i not in seen for i in range(t*1800,(t+1)*1800)) for t in range(10)]
        gpu.bar([i+offset for i in range(1,11)],missing,width=.34,color=colors[mode],
                label=f"{mode.upper() if mode=='nvidia' else 'Intel'}   {sum(missing)/180:.2f}% missed")
    gpu.axhline(9,color=colors["warning"],ls="--",lw=1,label="0.5% reference")
    gpu.legend(loc="lower right",bbox_to_anchor=(1,1.02),ncol=3,fontsize=9,frameon=False)
    gpu.set_xticks(range(1,11))
    gpu.set_xlabel("Playback minute   /   reverse prepared   /   1,800 expected frames")
    gpu.yaxis.set_major_locator(MaxNLocator(integer=True,nbins=5))

    timing.set_title("Flash offset from the matching PCM impulse",loc="left",pad=16,weight="bold")
    timing.axhspan(-20,20,color="#e4f5ef")
    timing.axhline(0,color=colors["ink"],lw=.85)
    expected=[i for i in range(108000) if i%899==7 or i==107999]
    for i in expected:
        x=i*1001/30000/60
        if i not in markers:
            timing.axvline(x,lw=1,color=colors["warning"],ls=":")
            continue
        y=markers[i]
        timing.scatter(x,y,s=19,color=colors["intel"] if abs(y)<=20 else colors["warning"],zorder=3)
    timing.set_xlim(-.4,60.5)
    timing.set_xticks(range(0,61,10))
    timing.set_xlabel("Elapsed program time (minutes)")
    timing.set_ylabel("Offset (ms)")
    timing.text(1,1.105,"Positive = late    /    shaded range ±20 ms",ha="right",
                transform=timing.transAxes,color=colors["soft"],size=9)
    fig.text(.073,.091,f"{len(markers)} of {len(expected)} flashes observed     ·     "
             f"{108000-len(lag):,} missing swaps     ·     "
             f"p95 absolute offset across all swaps   {percentile([abs(x) for x in lag.values()],.95):.2f} ms",
             size=10,weight="bold")
    fig.text(.073,.048,"The timing run uses a small marker window. It measures software presentation against the output device, before scan-out and speaker delay.",
             size=9,color=colors["soft"])
    fig.savefig(root/"playback.png",facecolor="white")


if __name__=="__main__":
    plot()
