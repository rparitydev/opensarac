// Self test: formats, audio, the catalogue
#include "selftest/common.h"

void runAssets() {
  if (section({"img", "txt", "dlg", "obj"}))
  for (const auto& n : names) {
    const std::string up = Vfs::normalize(n);
    const std::string ext = up.substr(up.rfind('.') + 1);
    if (ext == "CCC" || ext == "CLZ" || ext == "BLZ" || ext == "RLE") {
      auto d = vfs->read(n);
      auto img = d ? decodeImage(n, *d) : std::nullopt;
      ++images;
      if (!img) {
        std::printf("FAIL image %s\n", n.c_str());
        ++imgFail;
        continue;
      }
      if (ext == "CLZ" || ext == "BLZ") {  // stream must yield exactly w*h*bpp bytes
        const size_t want = size_t(img->width) * img->height * size_t(ext == "CLZ" ? 2 : 1);
        if (lzw16Decode(d->data() + 4, d->size() - 4).size() != want) {
          std::printf("FAIL size %s\n", n.c_str());
          ++imgFail;
        }
      }
    } else if (ext == "OB$") {
      ++objects;
      std::string e;
      auto d = vfs->read(n);
      if (!d || !parseObject(*d, &e)) {
        std::printf("FAIL object %s: %s\n", n.c_str(), e.c_str());
        ++objFail;
      }
    } else if (ext == "FNP" || ext == "FN2" || ext == "FAA") {
      auto d = vfs->read(n);
      ++images;
      if (!d || !decodeFont(n, *d)) {
        std::printf("FAIL font %s\n", n.c_str());
        ++imgFail;
      }
    } else if (ext.size() == 3 && ext[1] == 'L' && ext[2] == '$' && vfs->read(n) && !vfs->read(n)->empty() &&
               (*vfs->read(n))[0] == 'Z') {  // compiled dialog
      ++dialogs;
      std::string e;
      if (!parseDialog(*vfs->read(n), &e)) {
        std::printf("FAIL dialog %s: %s\n", n.c_str(), e.c_str());
        ++dlgFail;
      }
    } else if (!ext.empty() && ext.back() == '$' && ext != "OB$" && ext != "RS$") {
      // load via the plain name the game would use (last char arbitrary, e.g. 'T')
      std::string plain = n.substr(0, n.size() - 1) + "T";
      ++texts;
      if (!loadTextLines(*vfs, plain)) {
        std::printf("FAIL text %s\n", n.c_str());
        ++txtFail;
      }
    }
  }
  // Animated dialog titles *.FL2 (A190, Flick.cpp): all 18 files decode; frame checksums equal tools/codecs_sarac.py
  // decode_fl2; ring mode continues with frame 2 after the last frame (FUN_0044e1d0).
  if (section({"flick"})) {
    int files = 0, bad = 0;
    for (const auto& n : names) {
      const std::string up = Vfs::normalize(n);
      if (up.size() < 4 || up.substr(up.size() - 4) != ".FL2") continue;
      ++files;
      auto d = vfs->read(n);
      auto f = d ? decodeFlick(*d) : std::nullopt;
      if (!f || f->frames < 2) { std::printf("FAIL flick %s\n", n.c_str()); ++bad; continue; }
      FlickPlayer pl(&*f);
      for (int i = 0; i < f->frames; ++i) pl.step();
      if (pl.index != f->frames || pl.pos != f->data.size()) { std::printf("FAIL flick end %s\n", n.c_str()); ++bad; }
    }
    auto sumAfter = [&](const char* name, int steps, int* index = nullptr) -> uint64_t {
      auto d = vfs->read(name);
      auto f = d ? decodeFlick(*d) : std::nullopt;
      if (!f) return 0;
      FlickPlayer pl(&*f);
      for (int i = 0; i < steps; ++i) pl.step();
      if (index) *index = pl.index;
      uint64_t sum = 0;
      for (uint16_t p : pl.canvas) sum += p;
      return sum;
    };
    int ringIndex = 0;
    const uint64_t c1 = sumAfter("DLG\\CARGO\\CARGO.FL2", 1), c5 = sumAfter("DLG\\CARGO\\CARGO.FL2", 5);
    const uint64_t c26 = sumAfter("DLG\\CARGO\\CARGO.FL2", 26), c27 = sumAfter("DLG\\CARGO\\CARGO.FL2", 27, &ringIndex);
    const uint64_t c2 = sumAfter("DLG\\CARGO\\CARGO.FL2", 2);
    const uint64_t a1 = sumAfter("DLG\\NAVIG\\AUTOPIL.FL2", 1), a21 = sumAfter("DLG\\NAVIG\\AUTOPIL.FL2", 21);
    flickOk = CK(files == 18) && CK(bad == 0) && CK(c1 == 47870105) && CK(c5 == 55245334) && CK(c26 == c1) &&
              CK(ringIndex == 2) && CK(c27 == c2) && CK(a1 == 50918943) && CK(a21 == 50912652);
  }
  // Mixer: a one-shot sound produces signal and ends; a looped one keeps playing.
  if (section({"audio"})) {
    Mixer mx(*vfs, 22050);
    const int h1 = mx.play(Sfx::Beep, 1.0f), h2 = mx.play(Sfx::Engine, 1.0f, 1.0f, true);
    std::vector<int16_t> buf(2 * 22050);
    mx.mix(buf.data(), 22050);  // 1 s
    long energy = 0;
    for (int16_t v : buf) energy += std::abs(int(v));
    audioOk = CK(h1 > 0) && CK(h2 > 0) && CK(energy > 0) && CK(!mx.playing(h1)) && CK(mx.playing(h2));
    // 3D (FUN_00494d10): Blow min 2000 / max 40000 from the table; volume linear in mB, pan +-1500, rear -500
    const float f[3] = {0, 0, 1}, r[3] = {1, 0, 0}, v0[3] = {0, 0, 0};
    const float near[3] = {0, 0, 1000}, mid[3] = {0, 0, 21000}, far[3] = {0, 0, 50000}, side[3] = {5000, 0, 0},
                back[3] = {0, 0, -1000}, away[3] = {0, 0, 3300};
    const Spatial sn = spatialize(near, v0, f, r, 2000, 40000), sm = spatialize(mid, v0, f, r, 2000, 40000),
                  sf = spatialize(far, v0, f, r, 2000, 40000), ss = spatialize(side, v0, f, r, 2000, 40000),
                  sb = spatialize(back, v0, f, r, 2000, 40000), sa = spatialize(near, away, f, r, 2000, 40000);
    const bool table = mx.minDist(Sfx::Blow) == 2000 && mx.maxDist(Sfx::Blow) == 40000 && mx.maxDist(Sfx::Hit) == 500;
    const bool formula = sn.mB == 0 && sn.pan == 0 && sm.mB == -5000 && sf.mB == -10000 && ss.pan == 1500 &&
                         sb.mB == -500 && std::abs(sa.freq - 0.9f) < 0.01f;
    Mixer mx3(*vfs, 22050);
    Mixer::Listener li;
    mx3.setListener(li);
    const float right[3] = {3000, 0, 0};
    mx3.play3d(Sfx::Blow, right, 1.0f);
    std::vector<int16_t> b3(2 * 4000);
    mx3.mix(b3.data(), 4000);
    long el = 0, er = 0;
    for (size_t i = 0; i < b3.size(); i += 2) { el += std::abs(int(b3[i])); er += std::abs(int(b3[i + 1])); }
    const bool stereo = er > el * 4 && el > 0;
    // FUN_00495e40 without velocity: the listener's -> no Doppler even with a moving listener; with a velocity
    // (player / MAAT, Poll FUN_00459830) moving apart lowers the pitch (factor 0x400 set -> 33000 - vr)
    Mixer mx4(*vfs, 22050);
    Mixer::Listener lm;
    lm.vel[2] = -3300;  // listener moving away from a source in front
    mx4.setListener(lm);
    const float ahead[3] = {0, 0, 5000}, still[3] = {0, 0, 0};
    const int hv = mx4.play(Sfx::Blow, 1.0f), hw = mx4.play(Sfx::Blow, 1.0f);
    mx4.setPosition(hv, ahead);
    mx4.setPosition(hw, ahead, still);
    const bool doppler = std::abs(mx4.voiceFreq(hv) - 1.0f) < 1e-4f && std::abs(mx4.voiceFreq(hw) - 0.9f) < 0.01f;
    // channel volume of the HIT (FUN_004bf7b0 -> FUN_00495750): 0 -> 784, 10 -> 904, >= 30 -> 1024 (0 mB)
    const bool chan = damageSoundVolume(0) == 0x310 && damageSoundVolume(10) == 904 && damageSoundVolume(40) == 1024 &&
                      channelMb(1024) == 0 && channelMb(0) == 0 && channelMb(904) == -1171;
    audioOk = CK(audioOk) && CK(table) && CK(formula) && CK(stereo) && CK(doppler) && CK(chan);
    std::printf("audio 3d: table %d formula %d (mid %d mB, side pan %d, rear %d, doppler %.3f) stereo %d (%ld/%ld)\n",
                table, formula, sm.mB, ss.pan, sb.mB, sa.freq, stereo, el, er);
  }
  // MIDI (SOUND\\MENU.MID / SUBMARIN.MID, loose files): parser + software synth for systems without GM synth (A143)
  if (section({"audio"})) {
    bool midiOk = true;
    for (const char* n : {"MENU.MID", "SUBMARIN.MID"}) {
      std::ifstream f(vfs->gameDir() / "SOUND" / n, std::ios::binary);
      const std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
      MidiSong song;
      const bool parsed = parseMidi(data, song);
      MidiSynth syn(11025);
      syn.load(song);
      std::vector<int16_t> buf(2 * 11025);
      long energy = 0;
      int maxVoices = 0;
      for (int sec = 0; sec < 4; ++sec) {
        syn.render(buf.data(), 11025);
        maxVoices = std::max(maxVoices, syn.activeVoices());
        for (int16_t v : buf) energy += std::abs(int(v));
      }
      const double len = song.length;
      // run past the end: the song starts again
      std::vector<int16_t> big(size_t(2 * 11025) * 2);
      for (double t = 4; t < len + 2; t += 2) syn.render(big.data(), 2 * 11025);
      const bool looped = syn.position() < len;
      const bool ok = parsed && song.tracks > 1 && song.events.size() > 500 && len > 30 && energy > 0 && maxVoices > 0 && looped;
      std::printf("midi %s: tracks %d events %zu length %.1f s, voices %d, energy %ld, loop %d\n", n, song.tracks,
                  song.events.size(), len, maxVoices, energy, looped);
      midiOk = midiOk && ok;
    }
    audioOk = CK(audioOk) && CK(midiOk);
  }
  // Catalogue: items with prices and display names
  cat = loadCatalog(*vfs);
  int priced = 0;
  for (const auto& it : cat.items) priced += (it.price[0] + it.price[1] + it.price[2] + it.price[3]) > 0;
  const CatalogItem* lt = cat.find(102);
  // Original price formulas (weights 125/125/250/125 buy, 75/75/150/75 sell, +10 % foreign; FUN_004aeb00)
  const CatalogItem *cart = cat.find(101), *kava = cat.find(41), *bronnis = cat.find(40);
  const bool pricesOk = cart && kava && bronnis && lt && buyPrice(*cart, false) == 5812 && buyPrice(*cart, true) == 6393 &&
                        sellPrice(*cart) == 3487 && buyPrice(*lt, false) == 7376 && buyPrice(*kava, false) == 240 &&
                        sellPrice(*kava) == 144 && sellPrice(*bronnis) == 3000 && buyPrice(*bronnis, false) == 5000;
  if (!gNoData)
  std::printf("prices: cart %d/%d/%d launcher %d kava %d/%d bronnis %d/%d -> %s\n", cart ? buyPrice(*cart, false) : 0,
              cart ? buyPrice(*cart, true) : 0, cart ? sellPrice(*cart) : 0, lt ? buyPrice(*lt, false) : 0,
              kava ? buyPrice(*kava, false) : 0, kava ? sellPrice(*kava) : 0, bronnis ? buyPrice(*bronnis, false) : 0,
              bronnis ? sellPrice(*bronnis) : 0, pricesOk ? "ok" : "FAIL");
  // FUN_004116c0 case 10: 153 RefinedFood is a real good "Nahrung" (q 1, p4 100); 151/152 only model ids
  const CatalogItem* food = cat.find(153);
  const CatalogItem* pack = cat.find(151);
  const bool foodOk = food && !food->noData && food->name == "Nahrung" && food->price[3] == 100 && food->q == 1 &&
                      pack && pack->noData;
  // RESOURCE.RS$ font table (FUN_00426480 'S' records, BFile_GetName XOR len+i): 4 = SARAC8A, 13 = ARIAL13
  bool fontTabOk = false;
  if (auto rs = vfs->read("RESOURCE.RS$")) {
    const auto ft = parseResourceFonts(*rs);
    fontTabOk = ft.size() == 8 && ft.count(4) && ft.at(4) == "FONTS\\sarac8a.faa" && ft.count(13) &&
                ft.at(13) == "FONTS\\arial13.fn2" && ft.count(5) && ft.at(5) == "FONTS\\alienft.fn2";
    Ui fui(*vfs);
    fontTabOk = fontTabOk && fui.fontId(4) && fui.fontId(13) && fui.fontId(3) && fui.fontId(22);
  }
  if (!gNoData) std::printf("resource fonts: %s\n", fontTabOk ? "ok" : "FAIL");
  catOk = !gNoData && CK(pricesOk) && CK(foodOk) && CK(fontTabOk) && CK(cat.items.size() > 60) && CK(priced > 40) && CK(lt->price[0] == 1300) &&
                     CK(lt->name.rfind("Leichte", 0) == 0);
  if (!gNoData)
  std::printf("catalog: %zu items, %d priced, item102='%s' %d/%d/%d/%d\n", cat.items.size(), priced,
              lt ? lt->name.c_str() : "?", lt ? lt->price[0] : 0, lt ? lt->price[1] : 0, lt ? lt->price[2] : 0,
              lt ? lt->price[3] : 0);
}
