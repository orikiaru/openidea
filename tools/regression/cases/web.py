"""HTTP integration scenarios manage their own peer and service fixtures."""
from regression_platform import SUFFIX, WINDOWS
from ..procs import REPO
from ..web import run_web
from ..web_coro import run_web_coro
from . import Case


def run_web_stop(options):
    from web_stop_probe import run_all
    run_all((options.bin_dir / ("webserver" + SUFFIX)).resolve(), REPO,
            ("windows-" if WINDOWS else "linux-") + options.expect_thread, options.port_offset)


CASES = (
    Case("web", "web", standalone=run_web),
    Case("web-coro", "web-coro", standalone=run_web_coro),
    Case("web-stop", "web-stop", standalone=run_web_stop, targeted_reason="slow-reader and stalled-reader shutdown deadlines"),
)
