/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011-2021 Bart Trzynadlowski, Nik Henson, Ian Curtis,
 **                     Harry Tuttle, and Spindizzi
 **
 ** This file is part of Supermodel.
 **
 ** Supermodel is free software: you can redistribute it and/or modify it under
 ** the terms of the GNU General Public License as published by the Free
 ** Software Foundation, either version 3 of the License, or (at your option)
 ** any later version.
 **
 ** Supermodel is distributed in the hope that it will be useful, but WITHOUT
 ** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 ** FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 ** more details.
 **
 ** You should have received a copy of the GNU General Public License along
 ** with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
 **/

/*
 * Model3.h
 *
 * Header file defining the CModel3 and CModel3Config classes.
 */

#ifndef INCLUDED_MODEL3_H
#define INCLUDED_MODEL3_H

#include "53C810.h"
#include "93C46.h"
#include "Crypto.h"
#include "IEmulator.h"
#include "JTAG.h"
#include "MPC10x.h"
#include "Real3D.h"
#include "PCI.h"
#include "Graphics/IRender3D.h"
#include "Util/NewConfig.h"
#include "RTC72421.h"
#include "SoundBoard.h"
#include "TileGen.h"
#include "Graphics/Render2D.h"
#include "DriveBoard/DriveBoard.h"
#include "Game.h"
#include "Inputs/Inputs.h"
#include "OSD/Outputs.h"
#include "CPU/PowerPC/ppc.h"
#include "Network/net_board.h"
#include "Util/NewConfig.h"
#include "Graphics/SuperAA.h"
#include "OSD/libretro/board_thread.h"

/*
 * FrameTimings
 *
 * Timings within a frame, in ticks of the CPU's performance counter, for debugging purposes
 */
struct FrameTimings
{
  UINT64 ppcTicks;
  UINT32 syncSize;
  UINT64 syncTicks;
  UINT64 renderTicks;
  UINT64 sndTicks;
  UINT64 drvTicks;
  UINT64 netTicks;
  UINT64 frameTicks;
  UINT64 frameId;
};

/*
 * CModel3:
 *
 * A complete Model 3 system.
 *
 * NOTE: Currently NOT re-entrant due to a non-OOP PowerPC core. Do NOT create
 * create more than one CModel3 object!
 */
class CModel3: public IEmulator
{
public:
  // IEmulator interface
  bool PauseThreads(void);
  bool ResumeThreads(void);
  void SaveState(blockfile_t *SaveState);
  void LoadState(blockfile_t *SaveState);
  void SaveNVRAM(blockfile_t *NVRAM);
  void LoadNVRAM(blockfile_t *NVRAM);
  void ClearNVRAM(void);
  void RunFrame(bool skipRender, INT16 *audio, unsigned audioFrames);
  void RenderFrame(void);
  void Reset(void);
  const Game &GetGame(void) const;
  void AttachRenderers(CRender2D *Render2DPtr, IRender3D *Render3DPtr, SuperAA *superAA);
  void AttachInputs(CInputs *InputsPtr);
  void AttachOutputs(COutputs *OutputsPtr);
  Result Init(void);
  // For Scripting tweaks
  Util::Config::Node& GetConfig() { return this->m_config; }

  // PCI configuration space handlers
  static UINT32 ReadPCIConfigSpace(void *object, unsigned device, unsigned reg, unsigned bits, unsigned offset);
  static void WritePCIConfigSpace(void *object, unsigned device, unsigned reg, unsigned bits, unsigned offset, UINT32 data);

  // Bus handlers
  UINT8 Read8(UINT32 addr);
  UINT16 Read16(UINT32 addr);
  UINT32 Read32(UINT32 addr);
  UINT64 Read64(UINT32 addr);
  void Write8(UINT32 addr, UINT8 data);
  void Write16(UINT32 addr, UINT16 data);
  void Write32(UINT32 addr, UINT32 data);
  void Write64(UINT32 addr, UINT64 data);

  /*
   * LoadGame(game, rom_set):
   *
   * Loads a game, copying in the provided ROMs and setting the hardware
   * stepping.
   *
   * Parameters:
   *    game      Game information.
   *    rom_set   ROMs.
   *
   * Returns:
   *    OKAY if successful, FAIL otherwise. Prints errors.
   */
  Result LoadGame(const Game &game, const ROMSet &rom_set);

  /*
   * GetDriveBoard(void):
   *
   * Returns a reference to the drive board.

   * Returns:
   *    Pointer to the drive board.
   */
  drive_board_t *GetDriveBoard(void);

  /*
   * GetTimings(void):
   *
   * Returns timings for the most recent frame, for debugging purposes.
   */
  FrameTimings GetTimings(void);

  /*
   * CModel3(config):
   * ~CModel3(void):
   *
   * Constructor and destructor for Model 3 class. Constructor performs a
   * bare-bones initialization of object; does not perform any memory
   * allocation or any actions that can fail. The destructor will deallocate
   * memory and free resources used by the object (and its child objects).
   *
   * Paramters:
   *    config  Run-time configuration. The reference should be held because
   *            this changes at run-time.
   */
  CModel3(Util::Config::Node &config);
  ~CModel3(void);

  /*
   * Private Property.
   * Tresspassers will be shot! ;)
   */
private:
  // Private member functions
  UINT8     ReadInputs(unsigned reg);
  void      WriteInputs(unsigned reg, UINT8 data);
  static UINT16 ReadSecurityRAM(void *object, UINT32 addr);

  UINT32    ReadSecurity(unsigned reg);
  void      WriteSecurity(unsigned reg, UINT32 data);
  void      SetCROMBank(unsigned idx);
  UINT8     ReadSystemRegister(unsigned reg) const;
  void      WriteSystemRegister(unsigned reg, UINT8 data);

  void RunMainBoardFrame(bool skipRender = false);    // Runs PPC main board for a frame
  void SyncGPUs(void);                                // Sync's up GPUs in preparation for rendering - must be called when PPC is not running
  void RunSoundBoardFrame(void);                      // Runs sound board for a frame
  void RunDriveBoardFrame(void);                      // Runs drive board for a frame
  void AttachNetBoard(void);                          // Connects or disconnects the net board as configured

  bool    StartThreads(void);                         // Starts all threads
  void    StopThreads(void);                          // Stops all threads

  static void RunMainBoardThread(void *data);         // Runs PPC main board for a frame, in step with render thread
  static void RunSoundBoardThread(void *data);        // Runs sound board for a frame, once the main board has run its own
  static void RunDriveBoardThread(void *data);        // Runs drive board for a frame, in step with render thread
  static void Render3DAttachMemory(void *object, const UINT32 *cullingRAMLo, const UINT32 *cullingRAMHi,
      const UINT32 *polyRAM, const UINT32 *vrom, const UINT16 *textureRAM);   // the Real3D's renderer
  static void Render3DSetStepping(void *object, int stepping);
  static void Render3DUploadTextures(void *object, unsigned level, unsigned x, unsigned y, unsigned width, unsigned height);
  static void Render3DSetSunClamp(void *object, bool enable);
  static void Render3DSetBlockCulling(void *object, bool enable);
  static float Render3DLosValue(void *object, int layer);
  static void Render3DBeginFrame(void *object);
  static void Render3DRenderFrame(void *object);
  static void Render3DEndFrame(void *object);
  static UINT8 DrivePosition(void *object, unsigned axis);   // the drive board's host
  static void DriveEffect(void *object, unsigned axis, int effect, float force);
  static void DriveDigit(void *object, unsigned index, UINT8 data);


  // Runtime configuration
  Util::Config::Node &m_config;
  bool m_multiThreaded;
  bool m_gpuMultiThreaded;
  bool m_skipRender;        // Frame skip hint passed to PPC thread

  // Game and hardware information
  Game m_game;
  int m_stepping;

  // Game inputs and outputs
  CInputs   *Inputs;
  COutputs  *Outputs;

  // Input registers (game controls)
  UINT8   inputBank;
  UINT8   serialFIFO1, serialFIFO2;
  UINT8   gunReg;
  int     adcChannel;

  // MIDI port
  UINT8   midiCtrlPort; // controls MIDI (SCSP) IRQ behavior

  // Emulated core Model 3 memory regions
  UINT8   *memoryPool;  // single allocated region for all ROM and system RAM
  UINT8   *ram;         // 8 MB PowerPC RAM
  UINT8   *crom;        // 8+128 MB CROM (fixed CROM first, then 64MB of banked CROMs -- Daytona2 might need extra?)
  UINT8   *vrom;        // 64 MB VROM (video ROM, visible only to Real3D)
  UINT8   *soundROM;    // 512 KB sound ROM (68K program)
  UINT8   *sampleROM;   // 8 MB samples (68K)
  UINT8   *dsbROM;      // 128 KB DSB ROM (Z80 program)
  UINT8   *mpegROM;     // 8 MB DSB MPEG ROM
  UINT8   *backupRAM;   // 128 KB Backup RAM (battery backed)
  UINT8   *securityRAM; // 128 KB Security Board RAM
  UINT8   *driveROM;    // 32 KB drive board ROM (Z80 program) (optional)
  UINT8   *netRAM;		// 64 KB RAM
  UINT8	  *netBuffer;	// 128 KB buffer
  UINT8   OutputRegister[2];   // Input/output register for driveboard and lamps

  // Banked CROM
  UINT8     *cromBank;    // currently mapped in CROM bank
  unsigned  cromBankReg;  // the CROM bank register

  // Security device
  bool      m_securityFirstRead = true;
  unsigned  securityPtr;  // pointer to current offset in security data

  // PowerPC
  PPC_FETCH_REGION  PPCFetchRegions[3];

  // Multiple threading
  bool        gpusReady;           // True if GPUs are ready to render
  bool        startedThreads;      // True if threads have been created and started
  INT16   *m_audio;         // Where the sound board writes the frame's audio
  unsigned m_audioFrames;   // Stereo frames of it
  board_thread_t m_ppcBoardThread = {};   // PPC main board thread
  board_thread_t m_soundBoardThread = {}; // Sound board thread
  board_thread_t m_driveBoardThread = {}; // Drive board thread

  // Frame timings
  FrameTimings timings;
  UINT64 m_soundTicks;

  // Other devices
  bus_t       m_bus;          // this machine's address space
  irq_t       IRQ;            // Model 3 IRQ controller
  mpc10x_t    PCIBridge;      // MPC10x PCI/bridge/memory controller
  pci_bus_t   PCIBus;         // Model 3's PCI bus
  scsi_t      SCSI;           // NCR 53C810 SCSI controller
  rtc_t       RTC;            // Epson RTC-72421 real-time clock
  eeprom_t    EEPROM;         // 93C46 EEPROM
  tilegen_t   TileGen;        // Sega 2D tile generator
  CRender2D   *Render2D;      // and the renderer its surfaces go to
  real3d_t    GPU;            // Real3D graphics hardware
  sound_board_t SoundBoard;     // Sound board
  dsb_t       *DSB;           // Digital Sound Board (type determined dynamically at load time)
  drive_board_t DriveBoard;   // Drive board
  crypto_t    m_cryptoDevice; // Encryption device
  jtag_t      m_jtag;         // JTAG interface
  SuperAA     *m_superAA;
  net_board_t NetBoard;       // Net board
  bool		m_runNetBoard;
};

#endif  // INCLUDED_MODEL3_H