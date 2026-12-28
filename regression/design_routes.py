"""Exercise representative projects in lite and the recursive matrix in full."""
import os

from tools.design_routes import main


if __name__ == "__main__":
    raise SystemExit(main(lite=os.getenv("VUL_REGRESSION_LEVEL") != "full"))
