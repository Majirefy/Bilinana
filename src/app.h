// bili-rg-ds-plus —— 原生双屏壳：浏览 + 播放控制台
#pragma once

#include <deque>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "bili_api.h"
#include "core.h"
#include "data.h"
#include "danmaku.h"
#include "gles_layer.h"
#include "live.h"
#include "ime.h"
#include "mock.h"
#include "playurl.h"
#include "video.h"
#include "platform.h"
#include "ui.h"

namespace duo {

void cleanupCaches(const fq::Paths& paths);

enum RightTab { RT_ABOUT = 0, RT_COMMENTS = 1, RT_PARTS = 2, RT_RELATED = 3 };

using fq::Canvas;
using fq::InputState;
using fq::Paths;
using fq::Platform;
using fq::TaskRunner;
using fq::Btn;

enum class Page { Home, Search, History, Favorites, Profile, Dynamic, Settings, Player, Live };

// 页面内的焦点分区
enum class Zone {
  Rail,
  HomeTabs,
  Grid,
  SearchBox,
  SearchChips,
  SearchResults,
  ProfileRows,
  DynamicFeed,
  SettingsRows,
  SettingsProfile,
  PlayerTransport,
  PlayerSettings,
  PlayerChips,
  PlayerTabs,
  PlayerBody,
};

struct App {
  Platform& plat;
  Canvas& canvas;
  Paths paths;
  TaskRunner tasks;
  TaskRunner previewTasks;  // 焦点简介的独立线程
  TaskRunner metaTasks;     // 15 条窗口简介/标签的预取线程

  struct MetaState {
    bool loading = false;
    bool ok = false;
    bili::CardMeta data;
    std::string err;
    double retryAt = 0;
    double startedAt = 0;
  };
  std::unordered_map<std::string, MetaState> meta;
  std::unordered_map<std::string, std::string> metaHint;
  std::deque<std::string> metaQueue;
  std::unordered_set<std::string> metaQueued;
  std::unordered_set<std::string> metaKeep;
  int metaInFlight = 0;
  int windowTab = -2;
  int windowFocus = -2;
  int windowSize = -1;
  std::string windowFocusBvid;

  Page page = Page::Home;
  Zone zone = Zone::Rail;
  int rail = 0;          // 0 首页 1 搜索 2 历史 3 收藏 4 我的 5 动态 6 设置
  int homeTab = 0;
  bool tabsWarmed = false;  // 首屏加载完后并行预热其他 tab
  int gridFocus = 0;
  int gridScroll = 0;
  // Touch drag-scrolling on the home grid: a press is held until release so a
  // swipe scrolls instead of opening the card under the finger.
  bool touchDragActive = false;
  bool touchDragMoved = false;
  int touchDragStartX = 0;
  int touchDragStartY = 0;
  int touchDragStartScroll = 0;
  int touchDragLastY = 0;
  double touchDragLastAt = 0;
  double touchScrollVel = 0;
  bool touchScrollFling = false;
  int touchListKind = 0;  // 0 none, 1 home, 2 search, 3 history, 4 favorites
  // 从播放页返回首页时恢复的焦点
  bool homeReturnValid = false;
  int homeReturnTab = 0;
  int homeReturnFocus = 0;
  int homeReturnScroll = 0;
  Page playerReturn = Page::Home;   // 播放页 B 返回的目标页

  int searchChip = 0;
  int searchResultFocus = 0;
  int searchResultScroll = 0;
  bool searchReturnValid = false;
  int searchReturnFocus = 0;
  int searchReturnScroll = 0;
  bool searchDone = false;
  int searchTab = 0;  // 0 视频 1 UP主 2 番剧影视 3 直播
  std::vector<Card> searchOther[3];
  bool searchOtherDone[3] = {false, false, false};
  bool searchOtherLoading[3] = {false, false, false};
  bool searchOtherError[3] = {false, false, false};
  bool searchOtherHasMore[3] = {true, true, true};
  std::string searchOtherErr[3];
  int searchOtherPage[3] = {1, 1, 1};
  int searchOtherGen[3] = {0, 0, 0};
  std::string query;

  int profileRow = 0;
  int settingsRow = 0;
  // 关于弹窗（作者信息固定公开，不含鉴权）
  bool showAbout = false;
  bool aboutFollowed[4] = {false, false, false, false};
  bool aboutFollowLoading[4] = {false, false, false, false};
  int aboutGen = 0;
  std::string aboutErr;
  SDL_Rect aboutFollowRects[4]{};
  int histFocus = 0, histScroll = 0;
  int favFocus = 0, favScroll = 0;

  // 动态页
  std::vector<Dynamic> dyns;
  bool dynLoading = false;
  bool dynLoaded = false;
  bool dynError = false;
  std::string dynErr;
  int dynGen = 0;
  int dynFocus = 0;
  int dynScroll = 0;
  int dynImage = 0;
  int dynPage = 1;
  long long dynOffset = 0;
  bool dynHasMore = true;
  bool dynLoadingMore = false;
  bool dynReturnValid = false;
  int dynReturnFocus = 0;
  int dynReturnScroll = 0;
  int dynReturnImage = 0;
  bool histReturnValid = false;
  int histReturnFocus = 0;
  int histReturnScroll = 0;
  bool favReturnValid = false;
  int favReturnFocus = 0;
  int favReturnScroll = 0;
  long long dynCommentOid = 0;
  int dynCommentType = 17;
  std::vector<Comment> dynComments;
  int dynCommentTotal = 0;
  int dynCommentCursor = 0;
  int dynCommentScroll = 0;
  bool dynCommentLoading = false;
  bool dynCommentLoaded = false;
  bool dynCommentPending = false;
  double dynCommentDue = 0;
  int dynCommentRetry = 0;
  std::string dynCommentErr;
  int dynCommentGen = 0;
  bool dynShowImage = false;
  int commentCtxType = 1;
  long long commentCtxOid = 0;

  // 真实数据
  bili::Auth auth;
  bool authReady = false;
  bool authLoading = true;
  std::string authErr;
  bool showLogin = false;
  int loginState = 0;  // 1 取码中 2 待扫码 3 已扫码 4 成功 5 失效 6 失败
  std::string loginMsg, loginErr;
  bili::QrLogin qr;
  double loginNextPoll = 0;
  int loginGen = 0;
  Profile me;
  std::vector<Card> homeCards[6];
  bool homeLoading[6] = {};
  bool homeLoaded[6] = {};
  bool homeError[6] = {};
  int homeGen[6] = {};
  std::string homeErr[6];
  int feedPage[6] = {1, 1, 1, 1, 1, 1};
  bool feedHasMore[6] = {true, true, true, true, true, true};
  bool feedLoadingMore[6] = {};

  std::vector<Card> historyCards;
  bool historyLoading = false, historyLoaded = false, historyError = false;
  int historyGen = 0;
  std::string historyErr;
  int historyPage = 1;
  bool historyHasMore = true, historyLoadingMore = false;
  long long historyMax = 0, historyViewAt = 0;
  std::vector<Card> favCards;
  bool favLoading = false, favLoaded = false, favError = false;
  int favGen = 0;
  std::string favErr;
  int favPage = 1;
  bool favHasMore = true, favLoadingMore = false;

  std::vector<Card> results;
  bool searchLoading = false, searchError = false;
  int searchGen = 0;
  std::string searchErr;
  int searchPage = 1;
  bool searchHasMore = true, searchLoadingMore = false;

  Detail detail;
  Interaction act;             // 播放页关注/点赞/投币/收藏真实状态
  int aboutAction = 0;         // 简介页操作焦点：0 关注 1 点赞 2 投币 3 收藏
  bool coinDisabled = true;     // B站投币风控（geetest4），暂时置灰不可用
  bool pseudoCoin = false;      // 一键三连动画产生的“伪投币”状态
  bool tripleActive = false;    // 正在长按点赞做三连
  bool tripleDone = false;      // 本轮回环已完成
  double tripleStart = 0;       // 长按开始时间
  double tripleLastSeen = 0;    // 最近一次收到触摸状态的时间
  int tripleX = 0, tripleY = 0; // 长按起点
  SDL_Rect tripleRect{};        // 点赞按钮区域
  int interactGen = 0;         // 切换视频后丢弃旧互动请求
  SDL_Rect aboutRects[4]{};    // 简介页四个可点区域的屏幕坐标（绘制时写入）
  int detailGen = 0;
  int prefetchTab = -1, prefetchFocus = -1;
  int prefetchAllTab = -1;
  double prefetchAllAt = 0;
  std::string previewBvid, previewDesc, previewTarget, previewErr;
  std::vector<std::string> previewTags;
  std::unordered_map<long long, std::string> pgcDescCache;  // 聚焦过的番剧简介
  double previewAt = 0;
  double previewRetryAt = 0;
  bool previewFetching = false;
  int previewGen = 0;

  std::unordered_set<std::string> coverQueued;
  std::unordered_set<std::string> coverFailed;

  Card cur;
  bool quit = false;
  double quitArmedUntil = 0;
  bool playing = false;
  double lastHistReport = 0;   // 上次心跳上报时间
  int lastHistPos = -1;        // 上次上报位置（秒）
  long long histAid = 0, histCid = 0;
  std::string histBvid;
  double pos = 0;
  double demoPos = 0;  // 截图调试：headless 播放态进度
  double dur = 1122;  // 18:42
  bool progressDrag = false;       // 正在拖动播放页进度条
  double progressDragPreview = 0;  // 拖动中的预览进度（秒），松手后才 seek
  int playerFocus = 0;  // 0..4 transport
  int playerSettingRow = 0;  // 0 清晰度 1 倍速 2 弹幕 3 音量
  int rightTab = 0;
  int rightCursor = 0;   // 推荐/分P 当前选中项
  int commentCursor = 0;
  int debugExpandComment = -1;
 // 评论当前选中项（SELECT 开关楼中楼）
  int rightScroll = 0;   // 列表像素滚动
  int aboutScroll = 0;   // 简介 tab 的滚动
  double lastStickAt = 0;
  double lastBrowseStickAt = 0;
  int quality = 2;         // 当前视频实际使用/高亮的清晰度：0=1080P60 1=1080P 2=720P60 3=480P 4=4K 5=自动
  int defaultQuality = 2;  // 外部设置里的默认清晰度（每个新视频先按它判断）
  int qualityFallback = -1; // 默认档不支持时，当前视频实际回退到的档位（-1 表示未回退）
  bool danmaku = true;
  bool showStats = true;
  bool topHidden = false;       // 上屏右上角 FPS/CPU/内存
  bool endNotified = false;    // EOF 后只做一次收尾（停 mpv + 重绘预览）
  bool showQuality = false;
  int qualityFocus = 0;

  // 直播
  LiveStream liveInfo;
  LiveChat liveChat;
  bool liveLoading = false, liveLoaded = false, liveError = false, liveVideoStarted = false;
  bool forceLivePortrait = false;
  std::string liveErr;
  int liveGen = 0;
  std::vector<LiveMsg> liveMsgs;
  struct LiveLine { std::string user; std::string text; };
  std::vector<LiveLine> liveLines;      // 已排版的弹幕行（两栏共用）
  bool liveLinesDirty = true;
  size_t liveRenderedCount = 0;
  double liveLastPaint = 0;
  int liveScroll = 0;
  Page liveReturn = Page::Home;
  int liveReturnTab = 5, liveReturnFocus = 0, liveReturnScroll = 0;
  bool liveShowQuality = false;
  int liveQualityFocus = 0;
  int liveQn = 250;

  // 播放内核
  VideoPlayer vid;
  PlayInfo playInfo;
  int playGen = 0;
  bool playLoading = false;
  bool tabCommentsLoading = false, tabCommentsLoaded = false;
  bool tabRelatedLoading = false, tabRelatedLoaded = false;
  bool vidReady = false;
  std::string vidErr;
  // 弹幕
  std::string dmPath;
  long long dmCid = 0;
  bool dmLoading = false, dmLoaded = false;
  std::string dmErr;
  int dmGen = 0;
  int volume = 80;
  double playRate = 1.0;

  int bodyScroll = 0;
  GlesLayer glesTopLayer, glesCardsLayer, glesChromeLayer, glesOverlayLayer;
  int commentPage = 1;
  bool commentLoadingMore = false;
  bool commentHasMore = false;
  bool commentTouchActive = false;
  bool commentTouchMoved = false;
  int commentTouchStartY = 0;
  int commentTouchLastY = 0;
  int commentTouchStartScroll = 0;
  double commentTouchLastAt = 0;
  double commentTouchVel = 0;
  bool commentTouchFling = false;

  bool showKeyboard = false;
  int keyFocus = 0;
  std::string keyBuf;
  ime::Engine pinyin;
  bool imeMode = true;
  std::string pinyinBuf;
  std::vector<std::string> cands;
  int candSel = 0;
  int danmakuArea = 100;
  std::vector<DanmakuItem> dmItems;

  double now = 0;
  double lastFrame = 0;
  uint64_t inputSeq = 0;
  bool dirty = true;
  std::string toast;
  double toastUntil = 0;
  bool quiet = false;  // 截图时抑制 toast

  // 上屏弹幕的相位（headless 演示用）
  double danmakuClock = 0;
  double statAt = 0;
  double statCpu = 0;
  long statMemMB = 0;

  bool toastOn() const { return now < toastUntil && !toast.empty(); }
  void notify(const std::string& s, double sec = 2.0) {
    if (quiet) return;
    toast = s;
    toastUntil = now + sec;
    dirty = true;
  }
};

void go(App& app, Page p);
void openPlayer(App& app, const Card& card);
void startLive(App& app, const Card& card);
void tickLive(App& app);
void drawLiveBottom(App& app);
void stopLive(App& app);
void setRightTab(App& app, int tab);
void openSearchTab(App& app, int tab);
void runSearch(App& app);
void initAuth(App& app);
void loadHome(App& app, int tab, bool force = false);
void loadMoreHome(App& app);
void loadMoreHistory(App& app);
void loadMoreFavorites(App& app);
void loadMoreSearch(App& app);
void loadSearch(App& app);
void loadDetail(App& app, const Card& card);
void loadHistory(App& app, bool force = false);
void loadFavorites(App& app, bool force = false);
void startLogin(App& app);
void reportHistoryNow(App& app, bool force);
void pollLogin(App& app);
void loadPlay(App& app);
void ensureDanmaku(App& app, long long cid);
void setDanmaku(App& app, bool on);
void setDanmakuArea(App& app, int percent);
void restartPlayback(App& app);
void stopPlayback(App& app);
void startVideo(App& app, const PlayInfo& info, double startPos);
void togglePlayback(App& app);
void seekPlayback(App& app, double delta);
const std::vector<Card>& cardsFor(App& app, int tab);
void tick(App& app, double dt);
void handleInput(App& app, InputState& in);
void render(App& app);
void scrollDynToFocus(App& app);
void selectDynAt(App& app, int idx);

}  // namespace duo
