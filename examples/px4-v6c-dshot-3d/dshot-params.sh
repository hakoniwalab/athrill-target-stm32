# DShot600 on the FMU outputs (TIM1: motors 1-4), as examples/px4-v6c-hakoniwa-dshot.
param set PWM_AUX_TIM0 -3
# A linear motor test: actuator_test value v gives the mixer output 1 + 1998 v (no thrust curve).
param set THR_MDL_FAC 0
# DShot 3D needs DSHOT_MIN 0 (PX4 module.yaml). 3D itself is switched on by trial.nsh.
param set DSHOT_MIN 0
param set DSHOT_3D_ENABLE 0
param save
