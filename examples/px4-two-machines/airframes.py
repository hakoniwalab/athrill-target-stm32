#!/usr/bin/env python3
"""Airframes for N x500 in one Hakoniwa Drone world, made from the release's one-aircraft x500.

    airframes.py <Hakoniwa Drone release> <new output directory> <N>

The output directory gets one model with N copies of the aircraft, 5 m apart to the east, and
drone_config_<i>.json for each. Aircraft 0 is where the single one is. Each aircraft gets a fixed
sensor-noise seed, so that a run repeats exactly.
"""
import json
import os
import re
import sys

if len(sys.argv) != 4:
    sys.exit(__doc__)
root, out, count = sys.argv[1], sys.argv[2], int(sys.argv[3])
os.makedirs(out)
base = json.load(open(f"{root}/config/drone/x500-athrill-px4/drone_config_0.json"))
model = open(f"{root}/{base['components']['droneDynamics']['mujoco']['modelPath']}").read()
start = model.index('    <body name="drone_base"')
end = model.rindex("    </body>") + len("    </body>\n")
body = model[start:end]
bodies = []
for i in range(count):
    one = re.sub(r'name="', f'name="d{i + 1}_', body)
    if i:
        # the model's y axis points left, so east is -y
        one = one.replace('pos="0 0 0.21"', f'pos="0 {-5 * i} 0.21"', 1)
    bodies.append(one)
open(f"{out}/drone.xml", "w").write(model[:start] + "".join(bodies) + model[end:])
for i in range(count):
    config = json.loads(json.dumps(base))
    dynamics = config["components"]["droneDynamics"]
    config["name"] = "Drone" if i == 0 else f"Drone{i}"
    config["simulation"]["logOutputDirectory"] = out
    config["simulation"]["randomSeed"] = 1 + i
    dynamics["mujoco"]["modelPath"] = f"{out}/drone.xml"
    dynamics["mujoco"]["modelName"] = f"d{i + 1}_drone_base"
    dynamics["mujoco"]["propNames"] = [f"d{i + 1}_{name}" for name in dynamics["mujoco"]["propNames"]]
    dynamics["position_meter"] = [0.0, 5.0 * i, dynamics["position_meter"][2]]
    json.dump(config, open(f"{out}/drone_config_{i}.json", "w"), indent=1)
