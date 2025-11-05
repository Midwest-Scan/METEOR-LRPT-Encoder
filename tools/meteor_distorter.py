import argparse
import re
from math import asin, atan, sin, cos
import numpy as np
import cv2

EARTH_RADIUS = 6371.0 # km

def sat2earth_angle(radius, height, angle):
    # Convert a viewing angle (from satellite) to Earth's internal (central) angle.
    return asin((radius+height)/radius * sin(angle)) - angle

def earth2sat_angle(radius, height, angle):
    # Convert Earth's internal (central) angle to a viewing angle (from satellite).
    return -atan(sin(angle)*radius / (cos(angle)*radius - (radius+height)))

def main():
    p = argparse.ArgumentParser(
        prog="meteor_distorter",
        description="Introduce METEOR-style swath distortion to an image."
    )
    p.add_argument("filename", type=str, help="path to the input image")
    p.add_argument("-s", "--swath", type=float, default=2800.0,
                   help="swath of the satellite in km (default: 2800)")
    p.add_argument("-a", "--altitude", type=float, default=820.0,
                   help="satellite altitude in km (default: 820)")
    p.add_argument("-w", "--width", dest="out_width", type=int, default=1568,
                   help="output width in pixels (default: 1568)")
    p.add_argument("-o", "--output", type=str,
                   help="path of the output image (default: input name with -distorted.png)")
    p.add_argument("-f", "--flip", action="store_true",
                   help="rotate 180°")
    args = p.parse_args()

    out_fname = args.output if args.output else re.sub(r"\..*$", "-distorted.png", args.filename)

    src_img = cv2.imread(args.filename, cv2.IMREAD_UNCHANGED)
    if src_img is None:
        raise FileNotFoundError("Could not open image")

    src_h, src_w = src_img.shape[:2]

    # Geometry
    view_angle_internal = args.swath / EARTH_RADIUS # Total internal (central) angle across the swath
    half_internal = view_angle_internal / 2.0
    # Viewing angle at the swath edge (magnitude, symmetric about 0)
    sat_edge = earth2sat_angle(EARTH_RADIUS, args.altitude, half_internal)

    # Output geometry
    out_w = int(args.out_width)
    out_h = src_h

    # Build mapping from output (distorted) x -> input (corrected) x.
    # For each output column, treat it as a uniform step in viewing angle (-sat_edge..+sat_edge),
    # convert that to internal angle with sat2earth_angle, then map onto the corrected input width
    # which is uniform in internal angle (-half_internal..+half_internal).
    abs_corr = np.zeros(out_w, dtype=np.float64)
    for x in range(out_w):
        # Viewing angle corresponding to this output column
        ang_view = ((x / out_w) - 0.5) * (2.0 * sat_edge)
        # Convert to Earth internal angle
        ang_internal = sat2earth_angle(EARTH_RADIUS, args.altitude, ang_view)
        # Normalize from [-half_internal, +half_internal] -> [0, src_w]
        abs_corr[x] = ((ang_internal / half_internal) + 1.0) * 0.5 * src_w

    # Create remap mesh
    xs, ys = np.meshgrid(abs_corr.astype(np.float32),
                         np.arange(out_h, dtype=np.float32))

    # Distort
    out_img = cv2.remap(src_img, xs, ys, cv2.INTER_CUBIC)

    amount = 0.3
    radius = 3
    out_img = cv2.addWeighted(out_img, amount+1, cv2.GaussianBlur(out_img, (0, 0), radius), -amount, 0)

    if args.flip:
        out_img = cv2.rotate(out_img, cv2.ROTATE_180)

    ok = cv2.imwrite(out_fname, out_img)
    if not ok:
        raise IOError("Failed to write output image to %s" % out_fname)

if __name__ == "__main__":
    main()
