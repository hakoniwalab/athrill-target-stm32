echo TRIAL-B start
# Each input is held for 1 s and followed by the marker (mixer output 1500, DShot 1548), so a stop (0) is told
# apart from the idle output in the ESC trace. Inputs are mixer outputs: v = (output - 1) / 1998.
# 1) control: 3D off, output 1000
actuator_test set -m 1 -v 0.750250 -t 3
sleep 1
actuator_test set -m 1 -v 0.500000 -t 3
sleep 1
actuator_test set -m 1 -v 0.750250 -t 3
param set DSHOT_3D_ENABLE 1
sleep 1
# 2) 3D on, default deadband 1000..1000: neutral 1000
actuator_test set -m 1 -v 0.500000 -t 3
sleep 1
actuator_test set -m 1 -v 0.750250 -t 3
param set DSHOT_3D_DEAD_L 950
param set DSHOT_3D_DEAD_H 1050
sleep 1
# 3) 3D on, deadband 950..1050: 949, 950, 1000, 1050, 1051
actuator_test set -m 1 -v 0.474474 -t 3
sleep 1
actuator_test set -m 1 -v 0.750250 -t 3
sleep 1
actuator_test set -m 1 -v 0.474975 -t 3
sleep 1
actuator_test set -m 1 -v 0.750250 -t 3
sleep 1
actuator_test set -m 1 -v 0.500000 -t 3
sleep 1
actuator_test set -m 1 -v 0.750250 -t 3
sleep 1
actuator_test set -m 1 -v 0.525025 -t 3
sleep 1
actuator_test set -m 1 -v 0.750250 -t 3
sleep 1
actuator_test set -m 1 -v 0.525526 -t 3
sleep 4
echo TRIAL-B done
