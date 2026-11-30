import glob
import pandas as pd
import matplotlib.pyplot as plt

df = pd.concat(pd.read_csv(p, comment="#") for p in sorted(glob.glob("results_*.csv")))
df["mops"] = df["ops_per_sec"] / 1e6

frames = []
for path in sorted(glob.glob("results_*.csv")):
    df = pd.read_csv(path, comment="#")
    df["cores"] = path.removeprefix("results_").removesuffix(".csv").replace("_", " & ")
    frames.append(df)
df = pd.concat(frames)
df["mops"] = df["ops_per_sec"] / 1e6

modes = ["single", "proxy", "bulk"]
pairs = df["cores"].unique()
width = 0.8 / len(pairs)

fig, ax = plt.subplots(figsize=(8, 4.5))
for i, pair in enumerate(pairs):
    s = df[df["cores"] == pair].groupby("mode")["mops"].agg(["median", "min", "max"]).loc[modes]
    x = [m + (i - (len(pairs) - 1) / 2) * width for m in range(len(modes))]
    err = [s["median"] - s["min"], s["max"] - s["median"]]
    ax.bar(x, s["median"], width, yerr=err, capsize=4, label=f"cpu {pair}")

ax.set_xticks(range(len(modes)), modes)
ax.set_yscale("log")
ax.set_ylabel("Million items / second (log scale)")
ax.set_title("SPSC FIFO throughput by core pair (median, min–max)")
ax.legend()
fig.tight_layout()
fig.savefig("throughput.png", dpi=150)
plt.show()