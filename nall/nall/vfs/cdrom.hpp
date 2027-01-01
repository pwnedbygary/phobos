#pragma once

#include <nall/cd.hpp>
#include <nall/file.hpp>
#include <nall/string.hpp>
#include <nall/decode/cue.hpp>
#if defined(ARES_ENABLE_CHD)
#include <nall/decode/chd.hpp>
#endif
#include <nall/decode/wav.hpp>
#include <nall/decode/zip.hpp>
#include <array>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace nall::vfs {

struct cdrom : file {
  ~cdrom() {
    {
      lock_guard<mutex> lk(_mutex);
      _cancelled = true;
    }
    _cv.notify_all();
    _thread.join();
  }

  static auto normalizeLocation(const string& location) -> string {
    string normalized = location;
    #if defined(_WIN32)
    normalized.transform("\\", "/");
    #endif
    return normalized;
  }

  static auto open(const string& location, const string& pathWithinArchive) -> std::shared_ptr<cdrom> {
    struct enable_make_shared : cdrom { using cdrom::cdrom; };
    auto instance = std::make_shared<enable_make_shared>();
    auto normalized = normalizeLocation(location);

    if (normalized.iendsWith(".mmi")) {
      instance->_archive = std::make_unique<Decode::ZIP>();
      if (!instance->_archive->open(normalized)) return {};

      maybe<Decode::ZIP::File> compressedFile = instance->_archive->findFile(pathWithinArchive);
      if (compressedFile && instance->loadCue(normalized, instance->_archive.get(), &compressedFile.get())) return instance;
    }

    return {};
  }

  static auto open(const string& location) -> std::shared_ptr<cdrom> {
    struct enable_make_shared : cdrom { using cdrom::cdrom; };
    auto instance = std::make_shared<enable_make_shared>();
    auto normalized = normalizeLocation(location);
    if(normalized.iendsWith(".cue") && instance->loadCue(normalized, nullptr, nullptr)) return instance;
#if defined(ARES_ENABLE_CHD)
    if(normalized.iendsWith(".chd") && instance->loadChd(normalized)) return instance;
#endif
    return {};
  }

  auto writable() const -> bool override { return false; }
  auto data() const -> const u8* override {
    if(_onDemand) {
      ensureImage();
      return _image.data();
    }
    wait(_size);
    return _image.data();
  }
  auto data() -> u8* override {
    if(_onDemand) {
      ensureImage();
      return _image.data();
    }
    wait(_size);
    return _image.data();
  }
  auto size() const -> u64 override { return _size; }
  auto offset() const -> u64 override { return _offset; }

  auto resize(u64 size) -> bool override {
    //unsupported
    return false;
  }

  auto seek(s64 offset, index mode) -> void override {
    if(mode == index::absolute) _offset  = (u64)offset;
    if(mode == index::relative) _offset += (s64)offset;
  }

  auto read() -> u8 override {
    if(_offset >= _size) return 0x00;
    u8 result;
    if(_onDemand) {
      if(_imageReady.load(std::memory_order_acquire)) {
        result = _image[_offset];
      } else {
        u64 sector = _offset / 2448;
        u32 within = _offset % 2448;
        if(within < 2352) {
          result = sectorData(sector)[within];
        } else {
          u64 index = sector * 96 + (within - 2352);
          result = index < _subchannel.size() ? _subchannel[index] : 0x00;
        }
      }
    } else {
      wait(_offset);
      result = _image[_offset];
    }
    _offset++;
    return result;
  }

  auto read(std::span<u8> span) -> void override {
    u64 done = 0;
    while(done < span.size() && _offset < _size) {
      if(_onDemand && _imageReady.load(std::memory_order_acquire)) {
        u64 take = min<u64>(span.size() - done, _size - _offset);
        memory::copy(span.data() + done, _image.data() + _offset, (u32)take);
        done += take;
        _offset += take;
        continue;
      }

      u64 sector = _offset / 2448;
      u32 within = _offset % 2448;
      u64 take = min<u64>(span.size() - done, 2448 - within);

      if(_onDemand) {
        if(within < 2352) {
          u64 dataCount = min<u64>(take, 2352 - within);
          const u8* data = sectorData(sector);
          memory::copy(span.data() + done, data + within, (u32)dataCount);
          done += dataCount;
          _offset += dataCount;
          continue;
        }
        u64 index = sector * 96 + (within - 2352);
        if(index + take <= _subchannel.size()) {
          memory::copy(span.data() + done, _subchannel.data() + index, (u32)take);
        } else {
          memory::fill(span.data() + done, (u32)take, (u8)0);
        }
      } else {
        if(within < 2352) {
          u64 dataCount = min<u64>(take, 2352 - within);
          wait(sector * 2448 + within + dataCount - 1);
        }
        memory::copy(span.data() + done, _image.data() + _offset, (u32)take);
      }
      done += take;
      _offset += take;
    }
    if(done < span.size()) memory::fill(span.data() + done, (u32)(span.size() - done), (u8)0);
  }

  auto write(u8 data) -> void override {
    if(_offset >= _size) return;
    if(_onDemand) {
      ensureImage();
    } else {
      wait(_offset);
    }
    _image[_offset++] = data;
  }

  auto wait(u64 offset) const -> void {
    if(_onDemand) return;  //CHD sectors decode on demand; there is no preload to wait for
    bool force = false;
    if(offset >= _size) {
      if(_size == 0) return;
      offset = _size - 1;
      force = true;
    }
    //subchannel data is always loaded
    if(offset % 2448 < 2352 || force) {
      if(_loadOffset.load(std::memory_order_acquire) > offset) return;
      unique_lock<mutex> lk(_mutex);
      _cv.wait(lk, [&]{
        return _cancelled || _loadOffset.load(std::memory_order_relaxed) > offset;
      });
    }
  }

private:
  auto advanceLoadOffset(u64 newOffset) -> bool {
    {
      lock_guard<mutex> lk(_mutex);
      if(_cancelled) return false;
      _loadOffset.store(newOffset, std::memory_order_release);
    }
    _cv.notify_all();
    return true;
  }

  auto finishLoad() -> void {
    {
      lock_guard<mutex> lk(_mutex);
      _loadOffset.store(_size, std::memory_order_release);
    }
    _cv.notify_all();
  }

  auto loadCue(const string& cueLocation, const Decode::ZIP* archive, const Decode::ZIP::File* compressedFile) -> bool {
    auto cuesheet = std::make_shared<Decode::CUE>();
    if(!cuesheet->load(cueLocation, archive, compressedFile)) return false;

    CD::Session session;
    session.leadIn.lba = -(CD::LeadInSectors + CD::Track1Pregap);
    session.leadIn.end = -CD::Track1Pregap - 1;

    s32 lbaFileBase = 0;
    s32 lbaIndex = 0;
    for(auto& file : cuesheet->files) {
      for(auto& track : file.tracks) {
        session.tracks[track.number].control = (track.type == "audio" ? 0b0000 : 0b0100) | track.flags;
        if(track.pregap) lbaFileBase += track.pregap();
        for(auto& index : track.indices) {
          if(index.lba >= 0) {
            session.tracks[track.number].indices[index.number].lba = lbaFileBase + index.lba;
            session.tracks[track.number].indices[index.number].end = lbaFileBase + index.end;
            if(index.number == 0 && track.pregap) {
              session.tracks[track.number].indices[index.number].lba -= track.pregap();
              session.tracks[track.number].indices[index.number].end -= track.pregap();
            }
          } else {
            // insert gap
            session.tracks[track.number].indices[index.number].lba = lbaIndex;
            if(index.number == 0)
              session.tracks[track.number].indices[index.number].end = lbaIndex + track.pregap() - 1;
            else
              session.tracks[track.number].indices[index.number].end = lbaIndex + track.postgap() - 1;
          }
          lbaIndex = session.tracks[track.number].indices[index.number].end + 1;
        }
        if(track.postgap) lbaFileBase += track.postgap();
      }
      lbaFileBase = lbaIndex;
    }
    session.leadOut.lba = lbaFileBase;
    session.leadOut.end = lbaFileBase + CD::LeadOutSectors - 1;

    // determine track and index ranges
    session.firstTrack = 0xff;
    for(u32 track : range(100)) {
      if(!session.tracks[track]) continue;
      if(session.firstTrack > 99) session.firstTrack = track;
      // find first index
      for(u32 indexID : range(100)) {
        auto& index = session.tracks[track].indices[indexID];
        if(index) { session.tracks[track].firstIndex = indexID; break; }
      }
      // find last index
      for(u32 indexID : reverse(range(100))) {
        auto& index = session.tracks[track].indices[indexID];
        if(index) { session.tracks[track].lastIndex = indexID; break; }
      }
      session.lastTrack = track;
    }

    _image.resize(2448ull * (CD::LeadInSectors + CD::LBAtoABA(lbaFileBase) + CD::LeadOutSectors));
    _size = _image.size();

    //preload subchannel data
    std::vector<u8> subchannel;
    if (compressedFile != nullptr) {
      auto subFile = archive->findFile({ Location::notsuffix(compressedFile->name), ".sub" });
      auto sbiFile = archive->findFile({ Location::notsuffix(compressedFile->name), ".sbi" });
      subchannel = loadSub(
        { Location::notsuffix(cueLocation), ".sub" },
        { Location::notsuffix(cueLocation), ".sbi" },
        archive,
        subFile ? &subFile.get() : nullptr,
        sbiFile ? &sbiFile.get() : nullptr,
        session
      );
    } else {
      subchannel = loadSub(
        { Location::notsuffix(cueLocation), ".sub" },
        { Location::notsuffix(cueLocation), ".sbi" },
        nullptr, nullptr, nullptr, session
      );
    }
    for(u64 sector : range(subchannel.size() / 96)) {
      memory::copy(_image.data() + sector * 2448 + 2352, 96, subchannel.data() + sector * 96, 96);
    }

    //load user data on separate thread
    _thread = thread::create(
    [this, archive, compressedFile, cueLocation, cuesheet = std::move(cuesheet)](uintptr) -> void {

    s32 lbaFileBase = 0;
    for(auto& file : cuesheet->files) {
      bool usingFileBuffer = false;
      size_t fileDataReadPos = 0;
      file_buffer fileBuffer;
      std::vector<u8> rawDataBuffer;
      std::span<const u8> rawDataView;
      if(compressedFile != nullptr) {
        auto filePathInArchive = file.archiveFolder;
        filePathInArchive.append(file.name);
        auto fileEntry = archive->findFile(filePathInArchive);
        if(fileEntry) {
          if(archive->isDataUncompressed(*fileEntry)) {
            rawDataView = archive->dataViewIfUncompressed(*fileEntry);
          } else {
            rawDataBuffer = archive->extract(*fileEntry);
            rawDataView = {rawDataBuffer.data(), rawDataBuffer.size()};
          }
        }
      } else {
        auto location = string{Location::path(cueLocation), file.name};
        fileBuffer = nall::file::open(location, nall::file::mode::read);
        usingFileBuffer = true;
      }
      if(auto skip = file.dataOffset + file.skipBytes()) {  //skip RIFF header and cut sectors
        if(usingFileBuffer) fileBuffer.seek(skip);
        else fileDataReadPos = skip;
      }
      for(auto& track : file.tracks) {
        if(track.pregap) lbaFileBase += track.pregap();
        for(auto& index : track.indices) {
          if(index.lba < 0) continue; // ignore gaps (not in file)
          for(s32 sector : range(index.sectorCount())) {
            auto lba = lbaFileBase + index.lba + sector;
            auto offset = 2448ull * (CD::LeadInSectors + (u64)CD::LBAtoABA(lba));
            auto target = _image.data() + offset;
            auto length = track.sectorSize();
            if(length == 2048) {
              //ISO: generate header + parity data
              memory::assign(target + 0,  0x00, 0xff, 0xff, 0xff, 0xff, 0xff);  //sync
              memory::assign(target + 6,  0xff, 0xff, 0xff, 0xff, 0xff, 0x00);  //sync
              auto msf = CD::MSF::fromABA(CD::LBAtoABA(lba));
              target[12] = BCD::encode(msf.minute);
              target[13] = BCD::encode(msf.second);
              target[14] = BCD::encode(msf.frame);
              target[15] = 0x01;  // mode
              if(usingFileBuffer) {
                fileBuffer.read({ target + 16, length });
              } else {
                memcpy(target + 16, rawDataView.data() + fileDataReadPos, length);
                fileDataReadPos += length;
              }
              CD::RSPC::encodeMode1({target, 2352});
            }
            if(length == 2352) {
              //BIN + WAV: direct copy
              if(usingFileBuffer) {
                fileBuffer.read({target, length});
              } else {
                memcpy(target, rawDataView.data() + fileDataReadPos, length);
                fileDataReadPos += length;
              }
            }
            if(!advanceLoadOffset(offset + 2448)) return;
          }
        }
        if(track.postgap) lbaFileBase += track.postgap();
      }
      lbaFileBase += file.sectorCount();
    }
    finishLoad();

    });

    return true;
  }
#if defined(ARES_ENABLE_CHD)
  auto loadChd(const string& location) -> bool {
    auto chd = std::make_shared<Decode::CHD>();
    if(!chd->load(location) || chd->dvd()) return false;  //a DVD's image isn't a CD's

    CD::Session session;
    session.leadIn.lba = -(CD::LeadInSectors + CD::Track1Pregap);
    session.leadIn.end = -CD::Track1Pregap - 1;

    s32 lbaIndex = 0;
    for(auto& track : chd->tracks) {
      session.tracks[track.number].control = track.type == "AUDIO" ? 0b0000 : 0b0100;
      for(auto& index : track.indices) {
        session.tracks[track.number].indices[index.number].lba = index.lba;
        session.tracks[track.number].indices[index.number].end = index.end;
        lbaIndex = session.tracks[track.number].indices[index.number].end + 1;
      }
    }

    session.leadOut.lba = lbaIndex;
    session.leadOut.end = lbaIndex + CD::LeadOutSectors - 1;

    // determine track and index ranges
    session.firstTrack = 0xff;
    for(u32 track : range(100)) {
      if(!session.tracks[track]) continue;
      if(session.firstTrack > 99) session.firstTrack = track;
      // find first index
      for(u32 indexID : range(100)) {
        auto& index = session.tracks[track].indices[indexID];
        if(index) { session.tracks[track].firstIndex = indexID; break; }
      }
      // find last index
      for(u32 indexID : reverse(range(100))) {
        auto& index = session.tracks[track].indices[indexID];
        if(index) { session.tracks[track].lastIndex = indexID; break; }
      }
      session.lastTrack = track;
    }

    const u64 totalSectors = (u64)(CD::LeadInSectors + CD::LBAtoABA(lbaIndex) + CD::LeadOutSectors);
    _onDemand = true;
    _size = 2448ull * totalSectors;
    _imageReady.store(false, std::memory_order_relaxed);
    _discSectors = (u64)lbaIndex;
    _chd = std::move(chd);

    //preload subchannel data only: data sectors decode on demand and are not held in _image
    _subchannel = loadSub(
      {Location::notsuffix(location), ".sub"},
      {Location::notsuffix(location), ".sbi"},
      nullptr, nullptr, nullptr, session
    );
    if(_subchannel.size() < totalSectors * 96) _subchannel.resize(totalSectors * 96, 0);

    _sectorCache.resize(sectorCacheSlots);
    for(auto& entry : _sectorCache) entry.imageSector = ~0ull;
    _sectorCacheNext = 0;
    _activeSector = ~0ull;
    _activeSectorData = nullptr;

    return true;
  }
#endif

  auto loadSub(
    const string& subLocation,
    const string& sbiLocation,
    const Decode::ZIP* archive,
    const Decode::ZIP::File* subFile,
    const Decode::ZIP::File* sbiFile,
    CD::Session& session
  ) -> std::vector<u8> {
    auto subchannel = session.encode((u32)abs(session.leadIn.lba) + (u32)session.leadOut.end + 1);
    const u64 overlayStartSectors = (u64)CD::LeadInSectors + (u64)CD::Track1Pregap;
    const u64 overlayStartBytes   = overlayStartSectors * 96;
    if(archive != nullptr && subFile != nullptr) {
      auto rawDataBuffer = archive->extract(*subFile);
      if(!rawDataBuffer.empty() && overlayStartBytes < subchannel.size()) {
        auto target = subchannel.data() + overlayStartBytes;
        auto maxLen = subchannel.size() - overlayStartBytes;
        auto length = std::min<u64>(maxLen, rawDataBuffer.size());
        memory::copy(target, (s64)length, rawDataBuffer.data(), length);
      }
    } else {
      auto overlay = nall::file::read(subLocation);
      if(!overlay.empty() && overlayStartBytes < subchannel.size()) {
        auto target = subchannel.data() + overlayStartBytes;
        auto maxLen = subchannel.size() - overlayStartBytes;
        auto length = std::min<u64>(maxLen, overlay.size());
        memory::copy(target, length, overlay.data(), length);
      }
    }

    auto sbi = archive != nullptr && sbiFile != nullptr
      ? archive->extract(*sbiFile)
      : nall::file::read(sbiLocation);
    patchSbi(subchannel, sbi);

    return subchannel;
  }

  void patchSbi(std::vector<u8>& subchannel, const std::vector<u8>& sbi) {
    if(sbi.size() < 4) return;
    if(sbi[0] != 'S' || sbi[1] != 'B' || sbi[2] != 'I' || sbi[3] != 0x00) return;

    u64 offset = 4;
    while(offset + 4 <= sbi.size()) {
      auto msf = CD::MSF::fromBCD(sbi[offset + 0], sbi[offset + 1], sbi[offset + 2]);
      auto format = sbi[offset + 3];
      offset += 4;

      u32 payloadSize = format == 1 ? 10 : format == 2 || format == 3 ? 3 : 0;
      if(!payloadSize || offset + payloadSize > sbi.size()) return;

      if(msf) {
        s64 sector = (s64)CD::LeadInSectors + msf.toABA();
        if(sector >= 0 && (u64)sector < subchannel.size() / 96) {
          auto* q = subchannel.data() + (u64)sector * 96 + 12;
          auto crc16 = CD::CRC16({q, 10}) ^ 0x8001;

          if(format == 1) memory::copy(q,      10, sbi.data() + offset, 10);
          if(format == 2) memory::copy(q + 3,  3, sbi.data() + offset,  3);
          if(format == 3) memory::copy(q + 7,  3, sbi.data() + offset,  3);

          q[10] = (u8)(crc16 >> 8);
          q[11] = (u8)(crc16 >> 0);
        }
      }

      offset += payloadSize;
    }
  }

#if defined(ARES_ENABLE_CHD)
  static constexpr u64 firstDiscSector = CD::LeadInSectors + CD::Track1Pregap;
  static constexpr size_t sectorCacheSlots = 16;

  struct CachedSector {
    u64 imageSector = ~0ull;
    std::array<u8, 2352> data{};
  };

  auto decodeSectorLocked(u64 imageSector, u8* out) const -> void {
    memory::fill(out, 2352, (u8)0);
    if(!_chd) return;
    if(imageSector < firstDiscSector) return;
    u64 lba = imageSector - firstDiscSector;
    if(lba >= _discSectors) return;

    auto sectorData = _chd->read((u32)lba);
    if(sectorData.size() == 2048) {
      //ISO: generate header + parity data
      memory::assign(out + 0,  0x00, 0xff, 0xff, 0xff, 0xff, 0xff);  //sync
      memory::assign(out + 6,  0xff, 0xff, 0xff, 0xff, 0xff, 0x00);  //sync
      auto msf = CD::MSF::fromABA(CD::LBAtoABA((s32)lba));
      out[12] = BCD::encode(msf.minute);
      out[13] = BCD::encode(msf.second);
      out[14] = BCD::encode(msf.frame);
      out[15] = 0x01;  // mode
      memory::copy(out + 16, 2048, sectorData.data(), sectorData.size());
      CD::RSPC::encodeMode1({out, 2352});
    } else if(!sectorData.empty()) {
      memory::copy(out, 2352, sectorData.data(), sectorData.size());
    }
  }

  //Returns a stable 2352-byte decoded frame for an image sector. The active sector is reused without locking for
  //byte-by-byte reads; changing sectors takes the CHD mutex and consults a small recent-sector cache so alternating
  //reads (for example a data frame and a nearby audio frame) do not decode the same frame twice.
  auto sectorData(u64 imageSector) const -> const u8* {
    if(_activeSector == imageSector && _activeSectorData) return _activeSectorData;
    const u8* result = nullptr;
    {
      lock_guard<mutex> lk(_chdMutex);
      for(auto& entry : _sectorCache) {
        if(entry.imageSector == imageSector) { result = entry.data.data(); break; }
      }
      if(!result) {
        if(imageSector < firstDiscSector || imageSector >= firstDiscSector + _discSectors) {
          result = _zeroSector.data();
        } else {
          auto& entry = _sectorCache[_sectorCacheNext++ % _sectorCache.size()];
          decodeSectorLocked(imageSector, entry.data.data());
          entry.imageSector = imageSector;
          result = entry.data.data();
        }
      }
    }
    _activeSector = imageSector;
    _activeSectorData = result;
    return result;
  }

  //Materializes the full raw 2448-byte-per-sector image for data()/write() callers; normal reads never need it.
  auto ensureImage() const -> void {
    if(_imageReady.load(std::memory_order_acquire)) return;
    lock_guard<mutex> lk(_chdMutex);
    if(_imageReady.load(std::memory_order_relaxed)) return;
    std::vector<u8> image;
    image.resize(_size);
    const u64 totalSectors = _size / 2448;
    for(u64 sector : range(totalSectors)) {
      auto* target = image.data() + sector * 2448;
      decodeSectorLocked(sector, target);
      u64 subIndex = sector * 96;
      if(subIndex + 96 <= _subchannel.size()) {
        memory::copy(target + 2352, 96, _subchannel.data() + subIndex, 96);
      }
    }
    _image = std::move(image);
    _imageReady.store(true, std::memory_order_release);
  }
#else
  auto sectorData(u64) const -> const u8* { return nullptr; }
  auto ensureImage() const -> void {}
#endif

  mutable std::vector<u8> _image;
  std::vector<u8> _subchannel;
  u64 _size = 0;
  u64 _offset = 0;
  bool _onDemand = false;
  mutable atomic<bool> _imageReady = false;
  atomic<u64> _loadOffset = 0;
  bool _cancelled = false;
  mutable mutex _mutex;
  mutable mutex _chdMutex;
  mutable condition_variable _cv;
  thread _thread;
  std::unique_ptr<Decode::ZIP> _archive;
#if defined(ARES_ENABLE_CHD)
  std::shared_ptr<Decode::CHD> _chd;
  u64 _discSectors = 0;
  mutable std::vector<CachedSector> _sectorCache;
  mutable size_t _sectorCacheNext = 0;
  mutable u64 _activeSector = ~0ull;
  mutable const u8* _activeSectorData = nullptr;
  mutable std::array<u8, 2352> _zeroSector{};
#endif
};

}
