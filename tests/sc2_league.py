"""Private integration test. Two real Linux clients, two Firefox profiles, one simulated result."""
from contextlib import ExitStack
from pathlib import Path
import os
import sys
import tempfile
import threading
import time

from playwright.sync_api import sync_playwright
from sc2_rematch import INIT, Client, RELAY, ROOT, launch

sys.path.insert(0, str(RELAY.parents[1] / "league"))
from league import Handler, League, ThreadingHTTPServer


def click(page, label):
    page.get_by_role("button", name=label, exact=True).click(timeout=15000)


def run(work, stack):
    league = League(work, "Test")
    port = 31000 + os.getpid() % 10000
    relay = launch(stack, RELAY, "--tcp-port", str(port), "--udp-port", str(port+1),
                   "--discover-port", str(port+2), "--http-port", str(port+3), cwd=work,
                   env=dict(os.environ, ES_LEAGUE_JOURNAL=str(league.journal)), stdout=-3)
    web = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    web.league = league
    threading.Thread(target=web.serve_forever, daemon=True).start()
    stack.callback(web.server_close)
    stack.callback(web.shutdown)
    pw = stack.enter_context(sync_playwright())
    browser = pw.firefox.launch(headless=True)
    stack.callback(browser.close)
    a, b = [browser.new_page(viewport={"width": 1280, "height": 900}) for _ in range(2)]
    for page, player in [(a, "NovaBlue"), (b, "OrbitGold")]:
        page.goto(f"http://127.0.0.1:{web.server_port}/")
        page.get_by_label("Player name").fill(player)
        click(page, "Create profile →")
        click(page, "Find opponent →")
    host, guest = [Client(stack, work, name, port) for name in ("Host", "Guest")]
    assert relay.poll() is None
    time.sleep(.6)
    for client in (host, guest):
        client.keys("Down", "Return")
    host.keys("Up", "Return")
    code, = host.wait(r"CODE (\d{4})")
    a.get_by_label("Room code").fill(code)
    click(a, "Share code")
    b.get_by_text(code, exact=True).wait_for(timeout=10000)
    guest.keys("Right", "Down", "Down", "Right", "Down", "Return", *code, "Return")
    for client in (host, guest):
        client.wait(r"Room #\d+ .*?\(2/2 players")
    guest.keys("Return")
    host.keys("Return")
    ticks = [c.wait(r"Synced tick=100 inputs=([0-9a-f]{8})") for c in (host, guest)]
    assert ticks[0] == ticks[1]
    print("Matching inputs at turn 100", ticks[0], flush=True)
    for client in (host, guest):
        client.keys("Control_L+F8")
    for page in (a, b):
        click(page, "NovaBlue")
    a.get_by_text("1216", exact=True).first.wait_for(timeout=12000)
    b.get_by_text("1184", exact=True).first.wait_for(timeout=12000)
    a.locator("summary").click()
    dest = ROOT / "build-ps4/league"
    dest.mkdir(parents=True, exist_ok=True)
    a.screenshot(path=dest / "standings.png", full_page=True)
    print("Relay match, two manual test reports and 1216/1184 standings passed")
    host.wait(INIT)
    time.sleep(.7)
    host.keys("Down","Return","Left","Left","Up","Return")
    host.wait(r"\[replay\] Playing local 1v1")
    assert host.wait(r"Synced tick=100 inputs=([0-9a-f]{8})") == ticks[0]
    host.wait("REPLAY COMPLETE")
    print("Offline replay matched through turn 100 and ended cleanly")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder, ExitStack() as stack:
        try:
            run(Path(folder), stack)
        except Exception:
            for log in Path(folder).rglob("client.log"):
                print(log, log.read_text(errors="replace")[-1400:])
            raise
