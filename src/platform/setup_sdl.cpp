#include "platform/setup_sdl.h"

#include <SDL3/SDL.h>

#include <cstdio>
#include <vector>

#include "core/own_texts.h"

namespace sarac {
namespace fs = std::filesystem;
namespace {

// OwnTexts gives the game fonts' code page; the system dialogs want UTF-8 (the setup texts use only Latin-1)
std::string utf8(const std::string& latin1) {
  std::string s;
  for (unsigned char ch : latin1) {
    if (ch < 0x80) {
      s += char(ch);
    } else {
      s += char(0xC0 | ch >> 6);
      s += char(0x80 | (ch & 0x3F));
    }
  }
  return s;
}

struct Pick {
  bool done = false, failed = false;  // failed: the system has no folder dialog (Linux without portal / zenity)
  std::optional<fs::path> dir;
};

void SDLCALL picked(void* userdata, const char* const* files, int) {
  auto* p = static_cast<Pick*>(userdata);
  if (files && files[0]) p->dir = fs::path(reinterpret_cast<const char8_t*>(files[0]));
  if (!files) {
    std::fprintf(stderr, "folder dialog: %s\n", SDL_GetError());
    p->failed = true;
  }
  p->done = true;
}

std::optional<fs::path> pickFolder(const fs::path& start, bool& failed) {
  Pick p;
  std::error_code ec;
  const std::string from = !start.empty() && fs::is_directory(start, ec) ? start.string() : std::string();
  SDL_ShowOpenFolderDialog(picked, &p, nullptr, from.empty() ? nullptr : from.c_str(), false);
  while (!p.done) {  // the answer comes with the event loop
    SDL_PumpEvents();
    SDL_Delay(20);
  }
  failed = p.failed;
  return p.dir;
}

}  // namespace

std::optional<fs::path> runSetup(const install::Located& where, const install::Check& c, const fs::path& textDir) {
  if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
    std::fprintf(stderr, "setup: %s\n", SDL_GetError());
    return std::nullopt;
  }
  std::vector<std::string> preferred;
  int n = 0;
  if (SDL_Locale** loc = SDL_GetPreferredLocales(&n)) {
    for (int i = 0; i < n; ++i)
      if (loc[i] && loc[i]->language) preferred.emplace_back(loc[i]->language);
    SDL_free(loc);
  }
  OwnTexts t;
  std::string terr;
  const std::string configured =
      install::valueFromConfig(install::userConfigFile(), "Language").value_or("");
  if (!t.load(textDir, install::setupLanguage(configured, preferred), &terr))
    std::fprintf(stderr, "own texts: %s\n", terr.c_str());

  std::string missing;
  for (const std::string& m : c.missing) missing += (missing.empty() ? "" : ", ") + m;
  std::error_code ec;
  std::string text = where.dir.empty()                 ? t.get("setup.none")
                     : !fs::is_directory(where.dir, ec) ? t.get("setup.gone", {where.dir.string()})
                                                        : t.get("setup.bad", {where.dir.string(), missing});
  fs::path start = where.dir.empty() ? fs::path() : where.dir.parent_path();
  std::optional<fs::path> result;
  for (;;) {
    const std::string title = utf8(t.get("setup.title")), body = utf8(text), choose = utf8(t.get("setup.choose")),
                      quit = utf8(t.get("setup.quit"));
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, quit.c_str()},
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, choose.c_str()},
    };
    const SDL_MessageBoxData box{SDL_MESSAGEBOX_INFORMATION, nullptr, title.c_str(), body.c_str(), 2, buttons, nullptr};
    int button = 0;
    if (!SDL_ShowMessageBox(&box, &button) || button != 1) break;
    bool failed = false;
    const auto dir = pickFolder(start, failed);
    if (failed) {  // no folder dialog on this system: the other ways
      const std::string how = utf8(t.get("setup.nodialog")) + "\n\n" + install::howTo(where, c);
      SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(), how.c_str(), nullptr);
      std::fprintf(stderr, "%s", how.c_str());
      break;
    }
    if (!dir) continue;  // cancelled: ask again
    std::string err;
    if (auto found = install::adoptGameDir(*dir, install::userConfigFile(), &err)) {
      std::printf("setup: game folder %s stored in %s\n", found->string().c_str(),
                  install::userConfigFile().string().c_str());
      result = found;
      break;
    }
    std::fprintf(stderr, "setup: %s\n", err.c_str());
    text = install::findGameIn(*dir) ? t.get("setup.unsaved", {install::userConfigFile().string(), err})
                                     : t.get("setup.notfound", {dir->string()});
    start = *dir;
  }
  SDL_QuitSubSystem(SDL_INIT_VIDEO);
  return result;
}

}  // namespace sarac
