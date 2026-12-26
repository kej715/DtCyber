#ifndef CCI_H
#define CCI_H

/*--------------------------------------------------------------------------
**
**  Copyright (c) 2024-2026, Joachim Siebold, Kevin Jordan
**
**  Name: cci.h
**
**  Description:
**      This file defines CCI constants, types, variables, macros and
**      function prototypes.
**
**  This program is free software: you can redistribute it and/or modify
**  it under the terms of the GNU General Public License version 3 as
**  published by the Free Software Foundation.
**
**  This program is distributed in the hope that it will be useful,
**  but WITHOUT ANY WARRANTY; without even the implied warranty of
**  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**  GNU General Public License version 3 for more details.
**
**  You should have received a copy of the GNU General Public License
**  version 3 along with this program in file "license-gpl-3.0.txt".
**  If not, see <http://www.gnu.org/licenses/gpl-3.0.txt>.
**
**--------------------------------------------------------------------------
*/

#include "npu.h"

/*
**  -------------
**  CCI Constants
**  -------------
*/
#define BlkOffTime              5
#define BlkOffDate              6
#define BlkOffP                 6
#define BlkOffLvl               7
#define BlkOffSP                7
#define BlkOffLt                8
#define BlkOffTt                9

#define CciWaitForTcbTimeout    5

/*
**  -------------------
**  CCI Macro Functions
**  -------------------
*/

/*
**  --------------------
**  CCI Type Definitions
**  --------------------
*/

/*
** CCI TIP types
*/
typedef enum
    {
    cciTipTTY=1,
    cciTipMODE4,
    cciTipHASP,
    cciTipBSC
    } CciTipType;

/*
** CCI device types
*/
typedef enum
    {
    cciDtCONSOLE = 0,
    cciDtCR,
    cciDtLP,
    cciDtCP,
    cciDtPR
    } CciDeviceType;

/*
** CCI terminal classes
*/
typedef enum
    {
    cciTcTTY = 1,
    cciTc2780 = 7,
    cciTc3780 = 8,
    cciTcHASP = 9,
    cciTcMODE4 = 10
    } CciTermClass;

/*
**  -------------------------------
**  CCI Function Prototypes
**  -------------------------------
*/

/*
** cci_async.c
*/
void cciAsyncProcessDownlineData(Tcb *tp, NpuBuffer *bp, bool last);
void cciAsyncProcessUplineNormal(Tcb *tp);

/*
**  cci_hasp.c
*/
void cciHaspMapDownlineData(Tcb *tp, NpuBuffer *bp);
void cciHaspSendUplineData(Tcb *tp, u8 *data, int len, u8 blockType, u8 dbc, u8 level);

/*
**  cci_hip.c
*/
bool cciHipIsReady(NetDevParam *netDevice);

/*
** cci_svm.c
*/
void cciSvmInit(void);
void cciSvmReset(void);
void cciSvmNpuInitResponse(void);
void cciSvmProcessBuffer(NpuBuffer *bp);
bool cciSvmConnectTerminal(Pcb *pp);
void cciSvmSendDiscRequest(Tcb *tp);
bool cciSvmIsReady(NetDevParam *netDevice);

/*
** cci_tip.c
*/
void cciTipInit(void);
void cciTipReset(void);
void cciTipProcessBuffer(NpuBuffer *bp, int priority);
void cciTipNotifySent(Tcb *tp, u8 blockSeqNo);
void cciTipInputReset(Tcb *tp);
void cciTipSendUserBreak(Tcb *tp, u8 bt);
void cciTipDiscardOutputQ(Tcb *tp);
void cciTipConfigureTerminal(Tcb *tp);
Tcb *cciTipFindTcbForCN(u8 cn);
void cciTipSendBlock(Tcb *tp, int len);
void cciTipSendMsg(Tcb *tp, int len);

#endif /* CCI_H */
