#include <cmath>
// bili-rg-ds-plus —— 入口：双屏壳主循环
#include <execinfo.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>
#include <sys/resource.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

#include <SDL.h>

#include "app.h"
#include "quality.h"
#include "core.h"
#include "mock.h"
#include "platform.h"
#include "volume.h"
#include "ui.h"
#ifdef BANANA
#include "banana_drm.h"
#endif

namespace {
using namespace duo;
using namespace fq;

void crashHandler(int sig) {
  void* bt[40];
  int n = backtrace(bt, 40);
  const char* tag = "\n=== CRASH ===\n";
  (void)!write(2, tag, strlen(tag));
  backtrace_symbols_fd(bt, n, 2);
  _exit(128 + sig);
}

void installCrashHandler() {
  struct sigaction sa {};
  sa.sa_handler = crashHandler;
  sa.sa_flags = SA_RESETHAND;
  sigaction(SIGSEGV, &sa, nullptr);
  sigaction(SIGABRT, &sa, nullptr);
  sigaction(SIGBUS, &sa, nullptr);
}

Page pageFromName(const std::string& s) {
  if (s == "search") return Page::Search;
  if (s == "history") return Page::History;
  if (s == "favorites" || s == "fav") return Page::Favorites;
  if (s == "profile" || s == "me") return Page::Profile;
  if (s == "dynamic" || s == "dyn") return Page::Dynamic;
  if (s == "settings") return Page::Settings;
  if (s == "player") return Page::Player;
  return Page::Home;
}

}  // namespace

int main(int argc, char** argv) {
  // 下屏 UI 让位给 mpv：mpv 子进程在 video.cpp 里把 nice 提回 0。
  setpriority(PRIO_PROCESS, 0, 10);
  installCrashHandler();

  std::string shotPath;
  double shotWait = 0.4;
  std::string startPage = "home";
  std::string startQuery;
  int startStab = -1;
  std::string startBvid;
  int startFocus = -1;
  int startDynFocus = -1;
  int startTab = -1;
  int startPtab = -1;
  bool startLoginFlag = false;
  bool startKeyboard = false;
  int startExpand = -1;
  int startQuality = -1;
  long long startSeason = 0;
  long long startLive = 0;
  bool startLivePortrait = false;
  bool startAbout = false;
  double startTriple = -1;
  bool startTripleDone = false;
  double startPos = 0;

  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--shot" && i + 1 < argc) shotPath = argv[++i];
    else if (a == "--wait" && i + 1 < argc) shotWait = atof(argv[++i]);
    else if (a == "--pos" && i + 1 < argc) startPos = atof(argv[++i]);
    else if (a == "--page" && i + 1 < argc) startPage = argv[++i];
    else if (a == "--query" && i + 1 < argc) startQuery = argv[++i];
    else if (a == "--stab" && i + 1 < argc) startStab = atoi(argv[++i]);
    else if (a == "--tab" && i + 1 < argc) startTab = atoi(argv[++i]);
    else if (a == "--login") startLoginFlag = true;
    else if (a == "--bvid" && i + 1 < argc) startBvid = argv[++i];
    else if (a == "--ptab" && i + 1 < argc) startPtab = atoi(argv[++i]);
    else if (a == "--expand" && i + 1 < argc) startExpand = atoi(argv[++i]);
    else if (a == "--focus" && i + 1 < argc) startFocus = atoi(argv[++i]);
    else if (a == "--dfocus" && i + 1 < argc) startDynFocus = atoi(argv[++i]);
    else if (a == "--quality" && i + 1 < argc) startQuality = std::clamp(atoi(argv[++i]), 0, 5);
    else if (a == "--about") startAbout = true;
    else if (a == "--season" && i + 1 < argc) startSeason = atoll(argv[++i]);
    else if (a == "--live" && i + 1 < argc) startLive = atoll(argv[++i]);
    else if (a == "--live-portrait") startLivePortrait = true;
    else if (a == "--triple" && i + 1 < argc) startTriple = atof(argv[++i]);
    else if (a == "--triple-done") startTripleDone = true;
    else if (a == "--kb") startKeyboard = true;

  }

  if (!shotPath.empty()) setenv("BILIRGDS_NO_PANELS", "1", 1);
  Paths paths = Paths::detect();
  paths.ensure();
  logInit(paths.data);
  logInfo("bili-rg-ds-plus start root=%s", paths.root.c_str());

#ifdef BANANA
  if (getenv("BILIRGDS_GLES_PROBE")) {
    BananaDrm probe;
    if (!probe.init(1024, 768)) {
      logError("gles probe: drm/egl init failed");
      return 2;
    }
    bool ok = probe.probeBottomGL(6);
    probe.shutdown();
    logInfo("gles probe: %s", ok ? "ok" : "failed");
    return ok ? 0 : 3;
  }
#endif

  ScreenInfo sc = detectScreen();
  Platform plat;
  if (!plat.init("Bilinana", sc)) {
    logError("platform init failed");
    return 1;
  }

  Canvas canvas(plat.renderer(), paths);
  bool fontOk = canvas.loadFont(paths.assets + "/fonts/wqy-microhei.ttc");
  if (!fontOk) fontOk = canvas.loadFont(paths.assets + "/fonts/SourceHanSansCN-Normal.ttf");
  logInfo("font loaded=%d", fontOk ? 1 : 0);

  App app{plat, canvas, paths};
  app.demoPos = startPos;
  app.showAbout = startAbout;
  app.quiet = !shotPath.empty();
  app.tasks.post([p = paths] { cleanupCaches(p); });
  app.debugExpandComment = startExpand;

  if (!app.pinyin.load(paths.assets + "/pinyin.dat")) {
    fq::logWarn("pinyin.dat load failed, IME falls back to English");
  } else {
    fq::logInfo("pinyin IME loaded: %zu entries", app.pinyin.size());
  }
  app.now = nowSeconds();
  {
    int v = loadVolumePref(paths.data + "/volume.ini");
    if (v >= 0) {
      app.volume = v;
      setSystemVolume(v);
    } else {
      v = systemVolume();
      if (v >= 0) app.volume = v;
    }
  }
  int qpref = loadQualityPref(paths.data + "/quality.ini");
  if (qpref >= 0) app.quality = app.defaultQuality = qpref;
  if (startQuality >= 0 && startQuality <= 5) app.quality = app.defaultQuality = startQuality;
  int dapref = loadDanmakuAreaPref(paths.data + "/danmaku.ini");
  if (dapref > 0) app.danmakuArea = dapref;
  int lq = loadLiveQnPref(paths.data + "/live.ini");
  if (lq > 0) app.liveQn = lq;
  int st = loadStatsPref(paths.data + "/stats.ini");
  if (st >= 0) app.showStats = (st != 0);
  initAuth(app);
  loadHome(app, 0);

  if (!startQuery.empty()) {
    app.query = startQuery;
    runSearch(app);
    if (startStab >= 0) openSearchTab(app, startStab);
  }
  if (startTab >= 0 && startTab < 6) {
    app.homeTab = startTab;
    loadHome(app, startTab, true);
  }
  if (startLive > 0) {
    app.forceLivePortrait = startLivePortrait;
    Card c;
    c.live = true;
    c.roomId = startLive;
    c.title = "直播加载中…";
    c.up = "直播间";
    openPlayer(app, c);
  }
  if (!startBvid.empty()) {
    Card c;
    c.bvid = startBvid;
    c.title = "加载中…";
    c.up = "";
    c.meta = "";
    c.dur = "";
    openPlayer(app, c);
  }
  if (startPtab >= 0 && startPtab < 4 && app.page == Page::Player) {
    setRightTab(app, startPtab);
  }
  if (startLoginFlag) startLogin(app);
  {
    Page p = pageFromName(startPage);
    if (!startBvid.empty() || startLive > 0) {
      // --bvid/--live 已 openPlayer，保留页面，不要被默认的 home 覆盖
    } else if (p == Page::Player) {
      auto feed0 = mockFeed(0);
      if (!feed0.empty()) openPlayer(app, feed0[0]);
    } else {
      go(app, p);
    }
    if (startFocus >= 0) {
      if (p == Page::Home) {
        app.gridFocus = startFocus;
        app.zone = Zone::Grid;
      } else if (p == Page::History) {
        app.histFocus = startFocus;
        app.zone = Zone::Grid;
      } else if (p == Page::Favorites) {
        app.favFocus = startFocus;
        app.zone = Zone::Grid;
      } else if (p == Page::Search) {
        app.searchResultFocus = startFocus;
        app.zone = Zone::SearchResults;
      } else if (p == Page::Dynamic) {
        app.dynFocus = startFocus;
        app.zone = Zone::DynamicFeed;
      } else if (p == Page::Settings) {
        app.settingsRow = startFocus;
        app.zone = Zone::SettingsRows;
      }
    }
  }

  if (startKeyboard) {
    app.page = Page::Search;
    app.showKeyboard = true;
    app.keyBuf = startQuery.empty() ? "搜索" : startQuery;
    app.pinyinBuf = startQuery.empty() ? "zhang" : "";
    app.cands.clear();
    if (!app.pinyinBuf.empty()) app.pinyin.candidates(app.pinyinBuf, app.cands, 24);
    app.candSel = 0;
    app.keyFocus = 0;
    app.zone = Zone::SearchBox;
  }

  if (startTriple >= 0) {
    app.tripleActive = true;
    app.tripleStart = app.now - startTriple;
    app.tripleLastSeen = app.now + 1e9;  // 调试截图不因无触摸而超时
  }

#ifdef BILIRGDS_STRESS
  // 长列表压测（仅压测构建）：BILIRGDS_STRESS_CARDS=N 注入 N 张卡片，不联网。
  // 配合 --shot --focus N-1 可以验证"滚到列表末尾"这一帧是否还活着。
  if (const char* sc = getenv("BILIRGDS_STRESS_CARDS")) {
    int n = std::atoi(sc);
    if (n < 0) n = 0;
    int t0 = (app.homeTab >= 0 && app.homeTab < 6) ? app.homeTab : 0;
    for (int t = 0; t < 6; ++t) {
      app.homeCards[t].clear();
      app.homeLoading[t] = false;
      app.feedLoadingMore[t] = false;
      app.feedHasMore[t] = false;
    }
    for (int i = 0; i < n; ++i) {
      Card c;
      c.bvid = "BVstress" + std::to_string(i);
      c.title = "压测卡片 #" + std::to_string(i) + " · 两行标题换行与省略号都要正常";
      c.up = "压力测试UP";
      c.meta = std::to_string(i) + ".0万播放 · 1234弹幕";
      c.dur = "03:21";
      c.seed = i % 12;
      c.tab = t0;
      c.desc = "长列表滚动压测";
      app.homeCards[t0].push_back(c);
    }
    fprintf(stderr, "stress: injected %d cards into tab %d\n", n, t0);
  }
  if (const char* ss = getenv("BILIRGDS_STRESS_SCROLL")) {
    app.zone = Zone::Grid;
    app.gridScroll = std::max(0, std::atoi(ss));
    app.gridFocus = app.gridScroll / (245 + 22) * 3;
  }
#endif
  if (startTripleDone) {
    app.tripleActive = true;
    app.tripleDone = true;
    app.tripleStart = app.now - 2.0;
    app.tripleLastSeen = app.now + 1e9;
    app.pseudoCoin = true;
    app.act.like = true;
    app.act.favorite = true;
    app.act.coin = 1;
  }
  if (startSeason > 0) {
    Card pc;
    pc.pgc = true;
    pc.seasonId = startSeason;
    pc.title = "加载中…";
    openPlayer(app, pc);
    if (startPtab >= 0 && startPtab < 4) setRightTab(app, startPtab);
  }
  const double startAt = nowSeconds();
  double last = startAt;
  bool shotDone = false;
  int extraFrames = 0;  // 一次输入后多提交两帧，防止单帧被合成器丢掉造成“慢一拍”

  while (!app.quit) {
    InputState in;
    if (!plat.pumpEvents(in)) break;
    app.now = nowSeconds();
    double dt = std::min(0.1, app.now - last);
    last = app.now;

    // 摇杆只有轴值时 anyAction() 为 false；播放暂停时 App 也不再每帧重绘，
    // 必须在轴值变化时也进入输入/渲染，否则右栏滚动会被整帧跳过。
    app.dirty = app.dirty || in.anyAction() || std::fabs(in.axisX) > 0.01f ||
                std::fabs(in.axisY) > 0.01f;
    app.tasks.poll();
    if (startDynFocus >= 0 && app.page == Page::Dynamic && !app.dyns.empty()) {
      int f = std::min<int>(startDynFocus, (int)app.dyns.size() - 1);
      if (app.dynFocus != f) { selectDynAt(app, f); app.zone = Zone::DynamicFeed; scrollDynToFocus(app); app.dirty = true; }
    }
    app.previewTasks.poll();
    app.metaTasks.poll();
    // tick 必须每帧跑：封面/简介的延时任务要靠它推进，不能只在 dirty 时跑
    tick(app, dt);
    if (app.vid.active()) app.vid.render();
    bool hadInput = app.dirty || app.playing;
    const bool inputNow = in.anyAction() || std::fabs(in.axisX) > 0.01f ||
                          std::fabs(in.axisY) > 0.01f;
    if (hadInput) {
      if (inputNow) ++app.inputSeq;
      handleInput(app, in);
    }
    // 播放中把下屏重绘降到约 12fps，把 CPU 让给 4K 解码；进度条仍会走。
    static double lastPlayDraw = 0;
    bool throttle = app.playing && !inputNow && extraFrames == 0;
    if (throttle && app.now - lastPlayDraw < 0.08) {
      SDL_Delay(8);
      continue;
    }
    if (!throttle) lastPlayDraw = app.now;
    if (hadInput || extraFrames > 0) {
      if (!hadInput) --extraFrames;

      double frameT0 = nowSeconds();
      plat.begin();
      render(app);
      double renderEnd = nowSeconds();
      plat.end();
      double frameEnd = nowSeconds();
      double frameMs = (frameEnd - frameT0) * 1000.0;
      double renderMs = (renderEnd - frameT0) * 1000.0;
      double presentMs = (frameEnd - renderEnd) * 1000.0;
      if (getenv("BILIRGDS_FPS")) {
        static int fpsFrames = 0;
        static double fpsAt = 0;
        static double fpsSum = 0;
        ++fpsFrames;
        fpsSum += frameMs;
        double t = nowSeconds();
        if (fpsAt == 0) fpsAt = t;
        if (t - fpsAt >= 1.0) {
          logInfo("fps %.1f frame %.1fms render %.1fms present %.1fms scroll=%d", fpsFrames / (t - fpsAt),
                  fpsSum / fpsFrames, renderMs, presentMs, app.gridScroll);
          fpsFrames = 0;
          fpsSum = 0;
          fpsAt = t;
        }
      }
      if (frameMs > 120.0) {
        static double lastSlowLog = 0;
        if (app.now - lastSlowLog > 2.0) {
          lastSlowLog = app.now;
          logWarn("slow frame %.0fms page=%d", frameMs, (int)app.page);
        }
      }
      // 单个 buffer 被合成器占满时 present 会丢帧；不能就这么清掉 dirty，
      // 否则十字键点一下移动了焦点，但画面这一帧被丢掉，看起来就是慢一拍。
      app.dirty = plat.frameDropped();
      if (hadInput) extraFrames = 2;
    } else {
      SDL_Delay(16);
    }

    if (!shotPath.empty() && !shotDone && app.now - startAt >= shotWait) {
      // 保证截图前至少完整画过一帧
      plat.begin();
      render(app);
      plat.end();
      if (plat.saveFrame(shotPath)) logInfo("shot saved: %s", shotPath.c_str());
      shotDone = true;
      break;
    }
  }

  app.tasks.join(500);
  app.previewTasks.join(300);
  app.metaTasks.join(300);
  plat.shutdown();
  logInfo("bili-rg-ds-plus exit");
  _exit(0);
}
