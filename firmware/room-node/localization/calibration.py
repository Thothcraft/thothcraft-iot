"""Calibration listing from the supplied brief, section 3."""
import numpy as np
from scipy.optimize import least_squares

def calibrate(measured, ground_truth):
    x, y = measured.T
    r = np.hypot(x, y)
    theta = np.arctan2(x, y)

    def residual(params):
        dr, dtheta = params

        predicted = np.column_stack([
            (r + dr) * np.sin(theta + dtheta),
            (r + dr) * np.cos(theta + dtheta)
        ])

        return (predicted - ground_truth).ravel()

    result = least_squares(
        residual,
        x0=[0, 0],
        loss="soft_l1",
        f_scale=0.2
    )

    return result.x
