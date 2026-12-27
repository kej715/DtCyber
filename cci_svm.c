/*--------------------------------------------------------------------------
**
**  Copyright (c) 2003-2026, Tom Hunter, Joachim Siebold, Kevin Jordan
**
**  Name: cci_svm.c
**
**  Description:
**      Perform emulation of the Service Message (SVM) subsystem in an NPU
**      consisting of a CDC 2550 HCP running CCI.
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
#define DEBUG 0

/*
**  -------------
**  Include Files
**  -------------
*/
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <assert.h>

#include "const.h"
#include "types.h"
#include "proto.h"
#include "cci.h"

/*
**  -----------------
**  Private Constants
**  -----------------
*/

/*
** Service Messages Function Codes
*/
#define FcConfLine                     0x0300
#define FcDelLine                      0x0301
#define FcConfTerm                     0x0302
#define FcRConfTerm                    0x0303
#define FcDelTerm                      0x0304


#define FcEnaLine                      0x0800
#define FcDisaLine                     0x0801
#define FcDiscLine                     0x0802

/*
** Service Messages Error Codes
*/
#define rcConfInvalidLineNumber        02
#define rcConfLineAlreadyConfigured    03
#define rcConfLineInvalidLineType      04
#define rcConfLineInvalidTermType      05

#define rcLnStatInvalidLineNumber      01
#define rcLnStatRequestInProgress      02
#define rcLnStatLineInvalidState       03

#define rcConfTermInvalidLine          02
#define rcConfTermAlreadyConfigured    03
#define rcConfTermNotConfigured        03
#define rcConfTermNoBufferForTcb       04
#define rcConfTermLineInoperative      06

#define rcDelTermInvalidLine           02
#define rcDelTermNotConfigured         03

#define rcTermOperational              00
#define rcTermInoperative              04

/*
** SFC return code masks
*/
#define SfcRetCodeSuccess              0x40;
#define SfcRetCodeError                0x80;

/*
** Service Message field codes
*/
#define BZOWNER                        5
#define BZLNSPD                        21

#define BSTCLASS                       5
#define BSOWNER                        12
#define BSCN                           13
#define BSNPU                          14
#define BSHOST                         15
#define BSNBL                          16
#define BSIPRI                         19
#define BSPGWIDTH                      28
#define BSBLKLL                        30
#define BSBLKLM                        31
#define BS2629                         32
#define NSNUMR                         33
#define BSSUPCC                        34
#define BSBAN                          35
#define BSEM                           36
#define BSCODE                         37

/*
** CCI response block offsets
*/
#define CciBlkOffLRC                   10  // Line respons code
#define CciBlkOffLLT                   11  // Line line type
#define CciBlkOffLCS                   12  // Configuration state
#define CciBlkOffNT                    13  // Number of terminals

#define MaxLineDefs                    128 // same as MaxClaPort

/*
**  -----------------------
**  Private Macro Functions
**  -----------------------
*/

/*
**  -----------------------------------------
**  Private Typedef and Structure Definitions
**  -----------------------------------------
*/
typedef enum
    {
    cciLnConfNotConfigured=0,
    cciLnConfConfigured,
    cciLnConfEnableRequested,
    cciLnConfOperationalNoTcbs,
    cciLnConfOperationalTcbsConfigured,
    cciLnConfDisableRequested,
    cciLnConfInoperativeNoTcbs,
    cciLnConfInoperativeTcbsConfigured,
    cciLnConfDisconnectRequested,
    cciLnConfInoperativeWaiting
    } CciLnConfState;

typedef enum
    {
    cciLnStatOperational=0,
    cciLnStatInoperative=4,
    cciLnStatNoRing,
    cciLnStatStop
    } CciLnState;

typedef struct cciLcb
    {
    u8             port;
    CciLnConfState configState;
    CciLnState     lineState;
    u8             lineType;
    u8             terminalType;
    u8             speedIndex;
    u8             numTerminals;
    } CciLcb;

/*
**  ---------------------------
**  Private Function Prototypes
**  ---------------------------
*/

static void cciSvmParseLnFnFv(u8 *block, int start, int end, CciLcb *lp);
static void cciSvmParseTFnFv(u8 *block, int start, int end, Tcb *tp);
static Tcb *cciSvmProcessTerminalConfig(u8 claPort, NpuBuffer *bp, CciLcb *lp);
static Tcb *cciSvmFindOwningConsole(Tcb *tp);
static void cciSvmNotifyTermDisconnect(Tcb *tp);
static Pcb *cciFindPcb(int port);
static u8 cciGetPortFromPcb(Pcb *pcbp);
static CciLcb *cciSvmGetLcbForPort(u8 port);

#if DEBUG
static char *cciSvmDevTypeToStr(u8 devType);
static char *cciSvmTipTypeToStr(u8 tipType);
#endif

/*
**  ----------------
**  Public Variables
**  ----------------
*/

/*
**  -----------------
**  Private Variables
**  -----------------
*/
static thread_local CciLcb cciLcbs[MaxLineDefs];

static u8 cciInitMsg[] =
    {
    0,             // DN
    0,             // SN
    0,             // CN
    4,             // BT = COMMAND
    1,             // PFC
    2,             // SFC
    3,             // CCP version
    1,             // CCP cycle
    1              // CCP level
    };

static u8 cciUnsoliLineStatusResponse[] =
    {
    0,             // DN
    0,             // SN
    0,             // CN
    4,             // BT = COMMAND
    6,             // PFC
    2,             // SFC Line status unsolicited response
    0,             // P
    0,             // SP
    0,             // RC
    0,             // LT
    0,             // CFS
    0              // NT
    };

static char disconnectMsg[] = "\r\nHost requests disconnect\r\n";

static thread_local u8 numLines;

#if DEBUG
static thread_local FILE *cciLog = NULL;
#endif

/*
 **--------------------------------------------------------------------------
 **
 **  Public Functions
 **
 **--------------------------------------------------------------------------
 */

/*--------------------------------------------------------------------------
**  Purpose:        Initialize SVM.
**
**  Parameters:     Name        Description.
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciSvmInit(void)
    {
    int    i;
    CciLcb *lp;

    /*
    ** Initialize LCBs.
    */
    for (i = 0; i < MaxLineDefs; i++)
        {
        lp = &cciLcbs[i];
        memset(lp, 0, sizeof(CciLcb));
        lp->configState = cciLnConfNotConfigured;
        }

    numLines = 0;
#if DEBUG
    if (cciLog == NULL)
        {
        char fName[32];
        sprintf(fName, "%ssvmlog.txt", netDevice->name);
        cciLog = fopen(fName, "wt");
        }
#endif
    }

/*--------------------------------------------------------------------------
**  Purpose:        Reset SVM.
**
**  Parameters:     Name        Description.
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciSvmReset(void)
    {
    int    i;
    CciLcb *lp;

    /*
    ** Initialize LCBs.
    */
    for (i = 0; i < MaxLineDefs; i++)
        {
        lp = &cciLcbs[i];
        memset(lp, 0, sizeof(CciLcb));
        lp->configState = cciLnConfNotConfigured;
        }

    numLines = 0;
    }

/*--------------------------------------------------------------------------
**  Purpose:        Start host connection sequence, send line enabled unsolicited status response to host
**
**  Parameters:     Name        Description.
**                  pcbp        PCB pointer
**
**  Returns:        TRUE if sequence started, FALSE otherwise.
**
**------------------------------------------------------------------------*/
bool cciSvmConnectTerminal(Pcb *pcbp)
    {
    u8     buf[16];
    u8     port;
    CciLcb *lp;

    port = cciGetPortFromPcb(pcbp);

    /*
    ** Build unsolicited line status response, line enabled
    */
    lp = cciSvmGetLcbForPort(port);
    if (lp->configState == cciLnConfInoperativeWaiting)
        {
        lp->configState = cciLnConfOperationalNoTcbs;
        lp->lineState   = cciLnStatOperational;
        memcpy(buf, cciUnsoliLineStatusResponse, sizeof(cciUnsoliLineStatusResponse));
        buf[6]  = port;
        buf[7]  = 0;
        buf[8]  = cciLnStatOperational;
        buf[9]  = lp->lineType;
        buf[10] = cciLnConfOperationalNoTcbs;
        buf[11] = 0; // no terminals
        npuBipRequestUplineStatic(buf, sizeof(cciUnsoliLineStatusResponse), 0, 0);

#if DEBUG
        fprintf(cciLog, "Port %02x connect terminal\n", port);
#endif

        return TRUE;
        }

#if DEBUG
    fprintf(cciLog, "Port %02x failed to connect terminal, state %d\n", port, lp->configState);
#endif

    return FALSE;
    }

/*--------------------------------------------------------------------------
**  Purpose:        Send a TCN/TA/R (terminal disconnect) to host.
**
**  Parameters:     Name        Description.
**                  tp          TCB pointer
**
**  Returns:        Nothing
**
**------------------------------------------------------------------------*/
void cciSvmSendDiscRequest(Tcb *tp)
    {
    u8     buf[16];
    CciLcb *lp;

    switch (tp->state)
        {
    case StTermConnecting:        // terminal is connecting
    case StTermConnected:         // terminal is connected
        /*
        **  Clean up flow control state and discard any pending output.
        */
        tp->xoff = FALSE;
        cciTipDiscardOutputQ(tp);

        /*
        **  Send TCN/TA/R message to request termination of connection.
        */
        lp = cciSvmGetLcbForPort(tp->cciPort);
        if (lp->configState == cciLnConfOperationalTcbsConfigured)
            {
            lp->configState = cciLnConfInoperativeTcbsConfigured;
            lp->lineState   = cciLnStatInoperative;
            memcpy(buf, cciUnsoliLineStatusResponse, sizeof(cciUnsoliLineStatusResponse));
            buf[6]  = tp->cciPort;
            buf[7]  = 0;
            buf[8]  = cciLnStatInoperative;
            buf[9]  = lp->lineType;
            buf[10] = cciLnConfInoperativeTcbsConfigured;
            buf[11] = lp->numTerminals;
            npuBipRequestUplineStatic(buf, sizeof(cciUnsoliLineStatusResponse), 0, 0);
            tp->state = StTermNpuRequestDisconnect;
#if DEBUG
            fprintf(cciLog, "Send TCN/TA/R for %.7s in state %d\n", tp->termName, tp->state);
#endif
            }
        break;

    case StTermIdle:                   // terminal is not yet configured or connected
    case StTermHostRequestDisconnect:  // disconnection has been requested by host
#if DEBUG
        logDtError(LogErrorLocation, "Warning - disconnect request ignored for %.7s in state %s\n",
                   tp->termName, npuSvmTermStates[tp->state]);
#endif
        // fall through
    case StTermNpuRequestDisconnect:   // disconnection has been requested by NPU/MDI
        break;

    default:
        logDtError(LogErrorLocation, "Unrecognized state %d during %.7s disconnect request\n",
                   tp->state, tp->termName);
        break;
        }
    }

/*--------------------------------------------------------------------------
**  Purpose:        Determine if host is ready for connection request
**
**  Parameters:     Name        Description.
**                  netDevice   pointer to network device parameters
**
**  Returns:        TRUE if host is ready to accept connections, FALSE
**                  otherwise.
**
**------------------------------------------------------------------------*/
bool cciSvmIsReady(NetDevParam *netDevice)
    {
    return cciHipIsReady(netDevice);
    }

/*--------------------------------------------------------------------------
**  Purpose:        Process service message from host.
**
**  Parameters:     Name        Description.
**                  bp          buffer with service message.
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciSvmProcessBuffer(NpuBuffer *bp)
    {
    u8        *block = bp->data;
    u8        *rp;
    u8        *rpHead;
    u8        port = 0;
    u8        cn;
    u8        rc;
    bool      err;
    u16       fCode;
    CciLcb    *lp = (CciLcb *)NULL;
    Tcb       *tp;
    Pcb       *pcbp = (Pcb *)NULL;
    u8        i;
    u8        tcbCn;
    NpuBuffer *respBuf;

    cn = block[BlkOffCN];

    if (cn != 0)
        {
        //
        // If service message has non-0 connection number, forward it to the TIP which
        // is better equipped to handle it.
        //
        cciTipProcessBuffer(bp, 0);
        return;
        }

    /*
    ** precheck
    */
    /*
    **  Ensure there is at least a minimal service message.
    */
    if (bp->numBytes < BlkOffSfc + 1)
        {
        /*
        **  Service message must be at least DN/SN/0/BSN/PFC/SFC.
        */
        logDtError(LogErrorLocation, "Short message: ");
        for (int i = 0; i < bp->numBytes; i++)
            {
            logDtError(LogErrorLocation, " %02x", bp->data[i]);
            }
        logDtError(LogErrorLocation, "\n");

        /*
        **  Release downline buffer and return.
        */
        npuBipBufRelease(bp);

        return;
        }

    fCode = (u16)((block[BlkOffPfc] << 8) | block[BlkOffSfc]);
    switch (fCode)
        {
    case FcConfLine:
    case FcEnaLine:
    case FcDiscLine:
    case FcDisaLine:
    case FcConfTerm:
    case FcRConfTerm:
    case FcDelTerm:
        port = block[BlkOffP];
        assert(block[BlkOffSP] == 0);

        if (port > MaxLineDefs)
            {
            /*
            **  Connection number out of range.
            */
            logDtError(LogErrorLocation, "Port number out of range %02x/%02x\n",
                       block[BlkOffPfc], block[BlkOffSfc]);

            /*
            **  Release downline buffer and return.
            */
            npuBipBufRelease(bp);

            return;
            }
        pcbp = cciFindPcb(port);
        if (pcbp == NULL)
            {
            /*
            **  illegal CLA port number
            */
            logDtError(LogErrorLocation, "Illegal CLA port %02x number  %02x/%02x\n",
                       port, block[BlkOffPfc], block[BlkOffSfc]);

            /*
            **  Release downline buffer and return.
            */
            npuBipBufRelease(bp);

            return;
            }

        if (pcbp->ncbp == NULL)
            {
            /*
            **  associated CLA port configured
            */
            logDtError(LogErrorLocation, "CLA port %02x not configured %02x/%02x\n",
                       port, block[BlkOffPfc], block[BlkOffSfc]);

            /*
            **  Release downline buffer and return.
            */
            npuBipBufRelease(bp);

            return;
            }
        lp = cciSvmGetLcbForPort(port);
        }

    /*
    ** allocate response buffer
    */
    respBuf = npuBipBufGet();
    if (respBuf == NULL)
        {
        /*
        ** No NPU buffer available for response
        */
        logDtError(LogErrorLocation, "No response buffer available for SVM messages %02x/%02x\n",
                   block[BlkOffPfc], block[BlkOffSfc]);

        /*
        **  Release downline buffer and return.
        */
        npuBipBufRelease(bp);

        return;
        }

    rp     = respBuf->data;
    rpHead = rp;
    *rp++  = netDevice->couplerNode;
    *rp++  = netDevice->npuNode;
    *rp++  = cn;
    *rp++  = BtHTCMD;

    /*
    ** process message
    */
    rc  = 0;
    err = FALSE;

    switch (fCode)
        {
    /*
    ** configure line
    */
    case FcConfLine:

        if (lp->configState != cciLnConfNotConfigured)
            {
            /*
            ** Line already configured
            */
            rc  = rcConfLineAlreadyConfigured;
            err = TRUE;
            break;
            }

        /*
        ** Validate line type
        */
        switch (block[BlkOffLt])
            {
        case 2: // FDX, dedicated, controlled, synchronous
        case 3: // FDX, dedicated, constant,   synchronous
        case 6: // FDX, switched,  constant,   asynchronous
        case 7: // FDX, dedicated, constant,   asynchronous
        case 9: // FDX, switched,  constant,   asynchronous
            break;

        case 1: // HDX, switched,  controlled, synchronous
        case 4: // HDX, dedicated, controlled, asynchronous
        case 5: // HDX, switched,  controlled, asynchronous
        case 8: // HDX, switched,  controlled, asynchronous
        default:
#if DEBUG
            logDtError(LogErrorLocation, "Port %02x unsupported line type %02x\n", port, block[BlkOffLt]);
            fprintf(cciLog, "Port %02x unsupported line type %02x\n", port, block[BlkOffLt]);
#endif
            rc  = rcConfLineInvalidLineType;
            err = TRUE;
            break;
            }
        if (err) break;

        /*
        ** Validate terminal type
        */
        switch ((block[BlkOffTt] >> 3) & Mask4)
            {
        case cciTipTTY:
            break;

        case cciTipHASP:
            break;

        default:
            rc  = rcConfLineInvalidTermType;
            err = TRUE;
            break;
            }
        if (err)
            {
 #if DEBUG
            logDtError(LogErrorLocation, "Port %02x unsupported terminal type %02x\n", port, block[BlkOffTt]);
            fprintf(cciLog, "Port %02x unsupported terminal type %02x\n", port, block[BlkOffTt]);
 #endif
            break;
            }
        pcbp->cciWaitForTcb = TRUE;
        lp->configState     = cciLnConfConfigured;
        lp->port            = port;
        lp->lineType        = block[BlkOffLt];
        lp->terminalType    = block[BlkOffTt];
        lp->lineState       = cciLnStatInoperative;
        pcbp->cciIsDisabled = TRUE;
        cciSvmParseLnFnFv(block, 10, bp->numBytes, lp);
        numLines++;

#if DEBUG
        fprintf(cciLog, "Port %02x LT %02x TT %02x configured\n", port, block[BlkOffLt], block[BlkOffTt]);
#endif
        break;

    /*
    ** enable line
    */
    case FcEnaLine:
        if (lp->configState != cciLnConfConfigured)
            {
            /*
            ** Line not configured
            */
 #if DEBUG
            logDtError(LogErrorLocation, "Port %02x invalid state %d on enable\n", port, lp->configState);
            fprintf(cciLog, "Port %02x invalid state %d on enable\n", port, lp->configState);
 #endif
            rc  = rcLnStatLineInvalidState;
            err = TRUE;
            break;
            }

        lp->configState     = cciLnConfInoperativeWaiting;
        pcbp->cciIsDisabled = FALSE;
        lp->lineState       = cciLnStatNoRing;
        rc                  = (u8)lp->lineState;
#if DEBUG
        fprintf(cciLog, "Port %02x enabled\n", port);
#endif
        break;

    /*
    ** disable line
    */
    case FcDisaLine:
        if (lp->configState != cciLnConfInoperativeWaiting)
            {
            /*
            ** Line not configured
            */
 #if DEBUG
            logDtError(LogErrorLocation, "Port %02x invalid state %d on disable\n", port, lp->configState);
            fprintf(cciLog, "Port %02x invalid state %d on disable\n", port, lp->configState);
 #endif
            rc  = rcLnStatLineInvalidState;
            err = TRUE;
            break;
            }

        lp->configState     = cciLnConfConfigured;
        lp->lineState       = cciLnStatInoperative;
        pcbp->cciIsDisabled = TRUE;
        rc                  = (u8)lp->lineState;
#if DEBUG
        fprintf(cciLog, "Port %02x disabled\n", port);
#endif
        break;

    /*
    ** disconnect line
    */
    case FcDiscLine:
        if (lp->configState == cciLnConfNotConfigured)
            {
            /*
            ** Line not configured
            */
 #if DEBUG
            logDtError(LogErrorLocation, "Port %02x invalid state %d on disconnect\n", port, lp->configState);
            fprintf(cciLog, "Port %02x invalid state %d on disconnect\n", port, lp->configState);
 #endif
            rc  = rcLnStatLineInvalidState;
            err = TRUE;
            break;
            }

        /*
        ** check, if we have already configured terminals
        */
        if (lp->numTerminals != 0)
            {
            /*
            ** line disconnect requested by host (not implemented)
            */
#if DEBUG
            logDtError(LogErrorLocation, "Port %02x unhandled host line disconnect request, state %d terminals %d\n",
                port, lp->lineState, lp->numTerminals);
            fprintf(cciLog, "Port %02x unhandled host line disconnect request, state %d terminals %d\n",
                port, lp->lineState, lp->numTerminals);
#endif
            rc = cciLnStatInoperative;
            break;
            }

        /*
        ** no terminals, set line to enabled state waiting for ring
        */
        lp->configState     = cciLnConfInoperativeWaiting;
        lp->lineState       = cciLnStatNoRing;
        pcbp->cciIsDisabled = FALSE;
        rc                  = (u8)lp->lineState;
#if DEBUG
        fprintf(cciLog, "Port %02x disconnected\n", port);
#endif
        break;

    /*
    ** configure terminal
    */
    case FcConfTerm:
        tp = cciSvmProcessTerminalConfig(port, bp, lp);
        if (tp != NULL)
            {
            tp->state = StTermConnected;
            npuNetSetMaxCN(tp->cn);

            /*
            ** notify connection
            */
            switch (tp->tipType)
                {
            case TtASYNC:
                npuAsyncNotifyTermConnect(tp);
                break;

            case TtHASP:
                npuHaspNotifyTermConnect(tp);
                break;

            default:
                break;
                }
            npuNetConnected(tp);
            }
        else
            {
            rc  = rcConfTermNoBufferForTcb;
            err = TRUE;
            break;
            }

        lp->configState = cciLnConfOperationalTcbsConfigured;
        lp->numTerminals++;
        pcbp->cciWaitForTcb = FALSE;

#if DEBUG
        fprintf(cciLog, "Port %02x CN %02x TIP %s (%d) TC %d DT %s (%d) stream %d configured\n", port, tp->cn, cciSvmTipTypeToStr(tp->tipType), tp->tipType,
            tp->params.fvTC, cciSvmDevTypeToStr(tp->deviceType), tp->deviceType, tp->streamId);
#endif
        break;

    /*
    ** reconfigure terminal
    */
    case FcRConfTerm:

        tcbCn = block[11];
        tp    = cciTipFindTcbForCN(tcbCn);

        /*
        ** line not configured
        */
        if (lp->configState == cciLnConfNotConfigured)
            {
 #if DEBUG
            logDtError(LogErrorLocation, "Port %02x invalid state %d on reconfigure\n", port, lp->configState);
            fprintf(cciLog, "Port %02x invalid state %d on reconfigure\n", port, lp->configState);
 #endif
            rc  = rcDelTermInvalidLine;
            err = TRUE;
            break;
            }

        if (tp->state == StTermIdle)
            {
 #if DEBUG
	    logDtError(LogErrorLocation, "Port %02x terminal not yet configured on reconfigure\n", port);
            fprintf(cciLog, "Port %02x terminal not yet configured on reconfigure\n", port);
 #endif
            rc  = rcDelTermNotConfigured;
            err = TRUE;
            break;
            }

        /*
        ** we have to check what to do here
        */
#if DEBUG
        fprintf(cciLog, "Port %02x CN %02x reconfigured\n", port, tp->cn);
#endif
        break;

    /*
    ** delete terminal
    */
    case FcDelTerm:
        tcbCn = block[11];
        tp    = cciTipFindTcbForCN(tcbCn);

        /*
        ** line not configured
        */
        if (lp->configState == cciLnConfNotConfigured)
            {
 #if DEBUG
            logDtError(LogErrorLocation, "Port %02x invalid state %d on delete\n", port, lp->configState);
            fprintf(cciLog, "Port %02x invalid state %d on delete\n", port, lp->configState);
 #endif
            rc  = rcDelTermInvalidLine;
            err = TRUE;
            break;
            }

        if (tp->state == StTermIdle)
            {
 #if DEBUG
	    logDtError(LogErrorLocation, "Port %02x terminal not yet configured on delete\n", port);
            fprintf(cciLog, "Port %02x terminal not yet configured on delete\n", port);
 #endif
            rc  = rcDelTermNotConfigured;
            err = TRUE;
            break;
            }

        if ((tp->state == StTermConnected) || (tp->state == StTermConnecting))
            {
            /*
            ** Host requests disconnect, output message to terminal
            */
            send(tp->pcbp->connFd, disconnectMsg, (int)strlen(disconnectMsg), 0);
            }

        if (tp->state == StTermNpuRequestDisconnect)

        /*
        ** notify disconnect if device type is DtCONSOLE
        */
            {
            cciSvmNotifyTermDisconnect(tp);
            }
        npuNetDisconnected(tp);
        pcbp->cciWaitForTcb = TRUE;

        /*
        ** reset Tcb
        */
        tcbCn = tp->cn;
        memset(tp, 0, sizeof(Tcb));
        tp->cn    = tcbCn;
        tp->state = StTermIdle;
        cciTipInputReset(tp);

        lp->numTerminals--;
        if (lp->numTerminals == 0)
            {
            lp->configState = cciLnConfInoperativeWaiting;
            lp->lineState   = cciLnStatNoRing;
            }

#if DEBUG
        fprintf(cciLog, "Port %02x CN %02x deleted\n", port, cn);
#endif
        break;

    default:
#if DEBUG
        fprintf(cciLog, "Unhandled service message request %x\n", fCode);
#endif
        break;
        }

    /*
    ** build response, process Sfc, add port and subport
    */
    *rp++ = block[BlkOffPfc];
    if (err)
        {
        *rp++ = block[BlkOffSfc] | SfcRetCodeError;
        }
    else
        {
        *rp++ = block[BlkOffSfc] | SfcRetCodeSuccess;
        }

    /*
    ** add port and subport, in this case lp points to the line control block
    */
    if (lp != (CciLcb *)NULL)
        {
        *rp++ = port;
        *rp++ = 0;
        }

    switch (fCode)
        {
    /*
    ** configure line, we do not consider invalid FN/FV at the moment
    */
    case FcConfLine:
        for (i = 0; i < 2; i++)
            {
            *rp++ = block[BlkOffP5 + i];                     // LT / TT
            }
        *rp++ = rc;
        break;

    /*
    ** enable line
    */
    case FcEnaLine:
        *rp++ = rc;
        if (err)
            {
            break;
            }
        *rp++ = lp->lineType;
        *rp++ = (u8)lp->configState;
        *rp++ = 0;
        break;

    /*
    **  disconnect line
    **  normal response is enable line response
    **  SFC is 0x80 for line inoperative
    */
    case FcDiscLine:
        if (err)
            {
            if (rc == cciLnStatInoperative)
                {
                *(rpHead + BlkOffSfc) = 0x80;
                }
            *rp = rc;
            }
        else
            {
            *(rpHead + BlkOffSfc) = 0x40;
            *rp++ = rc;
            *rp++ = lp->lineType;
            *rp++ = (u8)lp->configState;
            *rp++ = lp->numTerminals;
            }
        break;

    /*
    **  disable line
    */
    case FcDisaLine:
        if (err)
            {
            *rp++ = rc;
            break;
            }
        *rp++ = 0;
        *rp++ = lp->lineType;
        *rp++ = (u8)lp->configState;
        *rp++ = lp->numTerminals;
        break;

    /*
    ** we do not care about invalid FN/FV at the moment
    */
    case FcConfTerm:
    case FcRConfTerm:
    case FcDelTerm:
        for (i = 0; i < 4; i++)
            {
            *rp++ = block[BlkOffP5 + i];                     // CA / TA / DT /CN
            }
        *rp++ = rc;
        break;
        }

#if DEBUG
    if (port > 0)
        {
        fprintf(cciLog, "Port %02x state %d LT %02x TT %02x speed %d terminals %d\n",
                port, lp->configState, lp->lineType, lp->terminalType, lp->speedIndex,
                lp->numTerminals);
        }
    if (cn > 0)
        {
        fprintf(cciLog, "Port %02x CA %02x TA %02x DT %02x CN %02x\n",
                port, tp->cciClusterAddress, tp->cciTerminalAddress, tp->cciDeviceType, cn);
        }
#endif

    /*
    ** send response and release buffer
    */
    respBuf->numBytes = (u16)(rp - rpHead);
    npuBipRequestUplineTransfer(respBuf);

    npuBipBufRelease(bp);
    }

/*--------------------------------------------------------------------------
**  Purpose:        Parse Line FN/FV for Service Messages
**
**  Parameters:     Name        Description.
**                  block       SM buffer address
**                  start       start index of FNFV SM tail
**                  end         length of SM
**                  lp          address of LCB
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciSvmParseLnFnFv(u8 *block, int start, int end, CciLcb *lp)
    {
    int i;

    block += start;
    for (i = start; i < end ; i += 2)
        {
        switch (*block)
            {
        case BZLNSPD:
            lp->speedIndex = *(block + 1);
            break;

        case BZOWNER:
            break;

        default:
            break;
            }
        block += 2;
        }
    }

/*--------------------------------------------------------------------------
**  Purpose:        Parse Terminal FN/FV for service messages
**
**  Parameters:     Name        Description.
**                  block       SM buffer address
**                  start       start index of FNFV SM tail
**                  end         length of SM
**                  tp          address of TCB
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciSvmParseTFnFv(u8 *block, int start, int end, Tcb *tp)
    {
    u8  fn;
    u8  fv;
    int i;

    block += start;
#if DEBUG
    fprintf(cciLog, "Port %02x CN %02x terminal params:\n", tp->pcbp->claPort, tp->cn);
#endif
    for (i = start; i < end ; i += 2)
        {
        fn = *block++;
        fv = *block++;
#if DEBUG
        fprintf(cciLog, "  FN %d FV %02x\n", fn, fv);
#endif
        switch (fn)
            {
        case BSTCLASS:
            break;

        case BSOWNER:
            break;

        case BSCN:
            tp->cn = fv;
            break;

        case BSNPU:
            break;

        case BSHOST:
            break;

        case BSNBL:
            break;

        case BSIPRI:
            break;

        case BSPGWIDTH:
            tp->params.fvPW = fv;
            break;

        case BSBLKLL:
            break;

        case BSBLKLM:
            break;

        case BS2629:
            break;

        case NSNUMR:
            break;

        case BSSUPCC:
            break;

        case BSBAN:
            break;

        case BSEM:
            break;

        case BSCODE:
            break;

        default:
            break;
            }
        }
    }

/*--------------------------------------------------------------------------
**  Purpose:        Send NPU initialized service message
**
**  Parameters:     Name        Description.
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciSvmNpuInitResponse(void)
    {
    npuBipRequestUplineStatic(cciInitMsg, sizeof(cciInitMsg), 0, 0);
    }

/*--------------------------------------------------------------------------
**  Purpose:        Process terminal configuration sm from host.
**
**  Parameters:     Name        Description.
**                  port        port number
**                  bp          buffer with service message.
**
**  Returns:        pointer to TCB if successful, NULL otherwise.
**
**------------------------------------------------------------------------*/
static Tcb *cciSvmProcessTerminalConfig(u8 claPort, NpuBuffer *bp, CciLcb *lp)
    {
    u8   cn;
    Pcb  *pcbp;
    Tcb  *tp;
    u8   *block;
    char tName[8];

#if DEBUG
    fprintf(cciLog, "Port %02x process terminal configuration request\n", claPort);
#endif

    pcbp = cciFindPcb(claPort);
    if (pcbp == NULL)
        {
#if DEBUG
        fprintf(cciLog, "Port %02x PCB not found\n", claPort);
#endif

        return NULL;
        }

    if (pcbp->connFd <= 0)
        {
#if DEBUG
        fprintf(cciLog, "Port %02x TCB not allocated because network connection is closed\n", claPort);
#endif

        return NULL;
        }

    /*
    **  Reset Tcb and extract configuration.
    */
    block = bp->data;
    cn    = block[11];
    tp    = cciTipFindTcbForCN(cn);
    if (tp->state != StTermIdle)
        {
#if DEBUG
        fprintf(cciLog, "Port %02x TCB for connection %02x not available\n", claPort, cn);
#endif

        return NULL;
        }

    memset(tp, 0, sizeof(Tcb));
    tp->cn                 = cn;
    tp->cciPort            = block[6];
    tp->cciClusterAddress  = block[8];
    tp->cciTerminalAddress = block[9];
    tp->cciDeviceType      = block[10];

    /*
    **  terminal name
    */
    switch (tp->cciDeviceType >> 5)
        {
    case cciDtCONSOLE:
        strcpy(tName, "CO");
        break;

    case cciDtCR:
        strcpy(tName, "CR");
        break;

    case cciDtLP:
        strcpy(tName, "LP");
        break;

    case cciDtCP:
        strcpy(tName, "CP");
        break;

    case cciDtPR:
        strcpy(tName, "PL");
        break;
    
default:
        strcpy(tName, "XX");
        break;
        }
    sprintf(tName + 2, "%X%XP%02X", tp->cciClusterAddress & Mask4, tp->cciTerminalAddress & Mask4, tp->cciPort);
    memcpy(tp->termName, tName, 7);

    /*
    **  Link TCB to its supporting PCB
    */
    tp->pcbp = pcbp;

    /*
    ** map CCI tip type to CCP tip type
    */
    switch ((lp->terminalType >> 3) & Mask4)
        {
    case cciTipTTY:
        tp->tipType = TtASYNC;
        break;

    case cciTipHASP:
        tp->tipType = TtHASP;
        break;

    case cciTipMODE4:
    case cciTipBSC:
    default:
#if DEBUG
        fprintf(cciLog, "Port %02x unsupported terminal type for terminal configuration: %02x\n",
                claPort, lp->terminalType);
#endif
        return NULL;
        }

    /*
    ** configure Terminal (set deviceType, code set and assign params)
    */
    cciTipConfigureTerminal(tp);

    /*
    **  Find owning console
    */
    tp->owningConsole = cciSvmFindOwningConsole(tp);
    if (tp->owningConsole == NULL)
        {
#if DEBUG
        fprintf(cciLog, "Port %02x failed to find owning console for %.7s\n", claPort, tp->termName);
#endif

        return NULL;
        }
    if (tp->owningConsole->state > StTermConnected) // owning console is disconnecting
        {
        return NULL;
        }

    /*
    **  Setup TCB with supported FN/FV values.
    */
    cciSvmParseTFnFv(block, 12, bp->numBytes, tp);

    /*
    **  Reset user break 2 status.
    */
    tp->breakPending = FALSE;

    /*
    **  Reset input buffer controls
    */
    cciTipInputReset(tp);

    /*
    **  Update maximum active connection number
    */
    npuNetSetMaxCN(tp->cn);

    return tp;
    }

/*--------------------------------------------------------------------------
**  Purpose:        Find the TCB of the owning console associated with a
**                  given TCB.  The owning console of an async terminal is
**                  itself, but the owning console of a HASP or Reverse HASP
**                  device is the first console device found for the given
**                  device's CLA port.
**
**  Parameters:     Name        Description.
**                  tp          TCB pointer
**
**  Returns:        pointer to TCB.
**
**------------------------------------------------------------------------*/
static Tcb *cciSvmFindOwningConsole(Tcb *tp)
    {
    int i;
    u8  claPort;
    Tcb *tp2;

    if ((tp->tipType == TtASYNC) || (tp->deviceType == DtCONSOLE))
        {
        return tp;
        }

    claPort = tp->pcbp->claPort;
    for (i = 1; i <= netDevice->maxCN; i++)
        {
        tp2 = &netDevice->tcbs[i];
        if ((tp2->state != StTermIdle) && (tp2->pcbp->claPort == claPort) && (tp2->deviceType == DtCONSOLE))
            {
            return tp2;
            }
        }
#if DEBUG
    logDtError(LogErrorLocation, "No owning console found for connection %u (%.7s)", tp->cn, tp->termName);
#endif

    return NULL; // owning console not found
    }

/*--------------------------------------------------------------------------
**  Purpose:        Notify TIP of terminal disconnection.
**
**  Parameters:     Name        Description.
**                  tp          TCB pointer
**
**  Returns:        Nothing
**
**------------------------------------------------------------------------*/
void cciSvmNotifyTermDisconnect(Tcb *tp)
    {
#if DEBUG
    fprintf(cciLog, "Notify TIP of %.7s disconnect in state %s\n", tp->termName, npuSvmTermStates[tp->state]);
#endif

    /*
    ** ASYNC only at the moment
    */
    npuAsyncNotifyTermDisconnect(tp);
    }

/*--------------------------------------------------------------------------
**  Purpose:        Find the PCB for a CCI port number
**
**  Parameters:     Name        Description.
**                  port        CCI port number
**
**  Returns:        pointer to PCB, or NULL if PCB not found.
**
**------------------------------------------------------------------------*/
Pcb *cciFindPcb(int port)
    {
    return npuNetFindPcb(port);
    }

/*--------------------------------------------------------------------------
**  Purpose:        Get the CCI port number from ap PCB structure
**
**  Parameters:     Name        Description.
**                  pcbp        pointer to PCB
**
**  Returns:        CCI port number
**
**------------------------------------------------------------------------*/
u8 cciGetPortFromPcb(Pcb *pcbp)
    {
    return pcbp->claPort;
    }

/*--------------------------------------------------------------------------
**  Purpose:        Get the line control block for a port number
**
**  Parameters:     Name        Description.
**                  pcbp        pointer to PCB
**
**  Returns:        CCI port number
**
**------------------------------------------------------------------------*/
CciLcb *cciSvmGetLcbForPort(u8 port)
    {
    return &cciLcbs[port];
    }

#if DEBUG
/*--------------------------------------------------------------------------
**  Purpose:        Translate a device type to a string representation
**
**  Parameters:     Name        Description.
**                  devType     the device type
**
**  Returns:        string representation
**
**------------------------------------------------------------------------*/
static char *cciSvmDevTypeToStr(u8 devType)
    {
    switch (devType)
        {
    case DtCONSOLE: return "CONSOLE";
    case DtCR:      return "CR";
    case DtLP:      return "LP";
    case DtCP:      return "CP";
    case DtPLOTTER: return "PL";
    default:        return "Unknown";
        }
    }

/*--------------------------------------------------------------------------
**  Purpose:        Translate a TIP type to a string representation
**
**  Parameters:     Name        Description.
**                  tipType     the TIP type
**
**  Returns:        string representation
**
**------------------------------------------------------------------------*/
static char *cciSvmTipTypeToStr(u8 tipType)
    {
    switch (tipType)
        {
    case TtASYNC: return "ASCYNC";
    case TtMODE4: return "MODE4";
    case TtHASP:  return "HASP";
    case TtX25:   return "X.25";
    case TtBSC:   return "BSC";
    case TtTT12:  return "RHASP";
    case TtTT13:  return "NJE";
    case Tt3270:  return "3270";
    default:      return "Unknown";
        }
    }
#endif
