/*-------------------------------------------------------------------------
**
**  Copyright (c) 2003-2026, Tom Hunter, Joachim Siebold, Kevin Jordan
**
**  Name: cci_svm.c
**
**  Description:
**      Perform emulation of the Terminal Interfacei Protocol (TIP) subsystem in an NPU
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

#include "const.h"
#include "types.h"
#include "proto.h"
#include "cci.h"

/*
**  -----------------
**  Private Constants
**  -----------------
*/
#define BtBlk     1
#define BtMsg     2
#define BtBack    3
#define BtCmd     4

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

/*
**  ---------------------------
**  Private Function Prototypes
**  ---------------------------
*/
#if DEBUG
static char *cciTipDevTypeToStr(u8 devType);
static char *cciTipTipTypeToStr(u8 devType);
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

#if DEBUG
static thread_local FILE *cciLog;
#endif

/*
 **--------------------------------------------------------------------------
 **
 **  Public Functions
 **
 **--------------------------------------------------------------------------
 */

/*--------------------------------------------------------------------------
**  Purpose:        Initialize TIP.
**
**  Parameters:     Name        Description.
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciTipInit(void)
    {
    int i;
    Tcb *tp;

#if DEBUG
    if (cciLog == NULL)
        {
        char fName[32];
        sprintf(fName, "%stiplog.txt", netDevice->name);
        cciLog = fopen(fName, "wt");
        }
#endif

    /*
    ** Initialize terminal class parameters
    */
    npuTipSetupDefaultTcParams();

    /*
    **  Initialise TCBs.
    */
    for (i = 0; i < MaxTcbs; i++)
        {
        tp = &netDevice->tcbs[i];
        memset(tp, 0, sizeof(Tcb));
        tp->cn    = (u8)i;
        tp->state = StTermIdle;
        cciTipInputReset(tp);
        }
    }

/*--------------------------------------------------------------------------
**  Purpose:        Reset TIP.
**
**  Parameters:     Name        Description.
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciTipReset(void)
    {
    int i;
    Tcb *tp;

    /*
    **  Initialise TCBs.
    */
    for (i = 0; i < MaxTcbs; i++)
        {
        tp = &netDevice->tcbs[i];
        memset(tp, 0, sizeof(Tcb));
        tp->cn    = (u8)i;
        tp->state = StTermIdle;
        npuTipInputReset(tp);
        }
    }

/*--------------------------------------------------------------------------
**  Purpose:        Process service message from host.
**
**  Parameters:     Name        Description.
**                  bp          buffer with service message.
**                  priority    priority
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciTipProcessBuffer(NpuBuffer *bp, int priority)
    {
    u8   *block;
    Tcb  *tp;
    u8   cn;
    bool last;
    Scb  *scbp;

    block = bp->data;

    /*
    **  Find associated terminal control block.
    */
    cn = block[BlkOffCN];
    tp = cciTipFindTcbForCN(cn);
    if (tp == NULL)
        {
#if DEBUG
        fprintf(cciLog, "Unexpected connection number %02x in message, PFC/SFC %02x/%02x\n", cn,
                block[BlkOffPfc], block[BlkOffSfc]);
#endif

        return;
        }

    switch (block[BlkOffBTBSN] & BlkMaskBT)
        {
    /*
    ** command block
    */
    case BtHTCMD:
        switch (block[BlkOffPfc])
            {
        /*
        ** Start input
        */
        case 1:
            switch (block[BlkOffSfc])
                {
            case 0: // initiate non-transparent input
                scbp = tp->scbp;
                if (scbp != NULL)
                    {
                    scbp->isDiscardingRecords = FALSE;
                    scbp->isStarted           = TRUE;
                    }
                break;

            case 1: // initiate transparent input
            case 2: // resume input
            default:
                logDtError(LogErrorLocation, "Unrecognized command received on connection %02x, %02x/%02x\n",
                    cn, block[BlkOffPfc], block[BlkOffSfc]);
                break;
                }
            break;

        /*
        ** Resume output
        */
        case 7:
            tp->breakPending = FALSE;
            break;

        default:
            logDtError(LogErrorLocation, "Unrecognized command received on connection %02x, %02x/%02x\n",
                cn, block[BlkOffPfc], block[BlkOffSfc]);
#if DEBUG
            {
            int i;
            fprintf(cciLog, "Unrecognized command received on connection %02x, %02x/%02x\n   ",
                    cn, block[BlkOffPfc], block[BlkOffSfc]);
            for (i = 0; i < bp->numBytes; i++)
                {
                fprintf(cciLog, " %02x", bp->data[i]);
                }
            fputs("\n", cciLog);
            }
#endif
            break;
            }

        /*
        **  Acknowledge any command (although most are ignored).
        */
        npuNetQueueAck(tp, (u8)(block[BlkOffBTBSN] & (BlkMaskBSN << BlkShiftBSN)));
        break;

    case BtHTBLK:
    case BtHTMSG:
        if (tp->state == StTermConnected)
            {
            last = (block[BlkOffBTBSN] & BlkMaskBT) == BtHTMSG;
            switch (tp->tipType)
                {
            case TtASYNC:
                cciAsyncProcessDownlineData(tp, bp, last);
                break;

            case TtHASP:
                cciHaspMapDownlineData(tp, bp);
                npuHaspProcessDownlineData(tp, bp, last);
                break;

            default:
                logDtError(LogErrorLocation, "Downline data for unrecognized TIP type %02x on connection %02x\n",
                           tp->tipType, tp->cn);
                }
            break;
            }
        else
            {
            /*
            **  Handle possible race condition while disconnecting. Acknowledge any
            **  packets arriving during this time, but discard the contents.
            */
            npuNetQueueAck(tp, (u8)(block[BlkOffBTBSN] & (BlkMaskBSN << BlkShiftBSN)));
            }
        break;

    case BtHTBACK:
        tp->uplineBlockLimit += 1;
#if DEBUG
        fprintf(cciLog, "Port %02x: ack for upline block from %.7s, ubl %d\n",
            tp->pcbp->claPort, tp->termName, tp->uplineBlockLimit);
#endif
        break;

    default:
#if DEBUG
        {
        int i;
        fprintf(cciLog, "Port %02x: unrecognized block type: %02X\n   ", tp->pcbp->claPort, block[BlkOffBTBSN] & BlkMaskBT);
        for (i = 0; i < bp->numBytes; i++)
            {
            fprintf(cciLog, " %02x", block[i]);
            }
        fputs("\n", cciLog);
        }
#endif
        break;
        }

    /*
    **  Release downline buffer.
    */
    npuBipBufRelease(bp);
    }

/*--------------------------------------------------------------------------
**  Purpose:        Send Data Block, apply correct BSN
**
**  Parameters:     Name        Description.
**                  tp          TCB pointer
**                  len         length of block
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciTipSendBlock(Tcb *tp, int len)

    {
    tp->inBuf[BlkOffBTBSN] = (u8)(BtHTBLK | (tp->uplineBsn << BlkShiftBSN));
    npuBipRequestUplineCanned(tp->inBuf, len);
    tp->uplineBsn = (tp->uplineBsn + 1) & Mask3;
    }

/*--------------------------------------------------------------------------
**  Purpose:        Send Data Msg, apply correct BSN
**
**  Parameters:     Name        Description.
**                  tp          TCB pointer
**                  len         length of block
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciTipSendMsg(Tcb *tp, int len)

    {
    tp->inBuf[BlkOffBTBSN] = (u8)(BtHTMSG | (tp->uplineBsn << BlkShiftBSN));
    npuBipRequestUplineCanned(tp->inBuf, len);
    tp->uplineBsn = (tp->uplineBsn + 1) & Mask3;
    }

/*--------------------------------------------------------------------------
**  Purpose:        Network has sent the data - generate acknowledgement.
**
**  Parameters:     Name        Description.
**                  tp          TCB pointer
**                  blockSeqNo  block sequence number
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciTipNotifySent(Tcb *tp, u8 blockSeqNo)
    {
    u8 buf[4];

    buf[BlkOffBTBSN] = BtHTBACK | (blockSeqNo & (BlkMaskBSN << BlkShiftBSN));
    npuBipRequestUplineStatic(buf, sizeof(buf), BlkOffCN, tp->cn);
    tp->uplineBsn = ((blockSeqNo >> BlkShiftBSN) + 1) & Mask3;
    }

/*--------------------------------------------------------------------------
**  Purpose:        Reset the input buffer state.
**
**  Parameters:     Name        Description.
**                  tp          TCB pointer
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciTipInputReset(Tcb *tp)
    {
    u8 *mp = tp->inBuf;

    /*
    **  Build upline data header.
    */
    *mp++ = netDevice->couplerNode;                   // DN
    *mp++ = netDevice->npuNode;                       // SN
    *mp++ = tp->cn;                                   // CN
    *mp++ = 0;                                        // BT
    *mp++ = 5;                                        // DBC (Interactive, No operation)
    *mp++ = 0;                                        // Time
    *mp++ = 0;                                        // Date
    *mp++ = 0;                                        // Level

    /*
    **  Initialise buffer pointers.
    */
    tp->inBufStart = mp;
    tp->inBufPtr   = mp;
    }

/*--------------------------------------------------------------------------
**  Purpose:        Send user break 1 or 2 to host (dummy routine for CCI)
**
**  Parameters:     Name        Description.
**                  tp          TCB pointer
**                  bt          break type (1 or 2)
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciTipSendUserBreak(Tcb *tp, u8 bt)
    {
    }

/*--------------------------------------------------------------------------
**  Purpose:        Discard the pending output queue, but generate required
**                  acknowledgments.
**
**  Parameters:     Name        Description.
**                  tp          TCB pointer
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciTipDiscardOutputQ(Tcb *tp)
    {
    NpuBuffer *bp;

    while ((bp = npuBipQueueExtract(&tp->outputQ)) != NULL)
        {
/*
 *      if (bp->doAckBsn)
 *          {
 *          blockAck[BlkOffCN]     = tp->cn;
 *          blockAck[BlkOffBTBSN] &= BlkMaskBT;
 *          blockAck[BlkOffBTBSN] |= bp->blockSeqNo;
 *          npuBipRequestUplineCanned(blockAck, sizeof(blockAck));
 *          }
 */
        npuBipBufRelease(bp);
        }
    }

/*--------------------------------------------------------------------------
**  Purpose:        Configure Terminal
**
**  Parameters:     Name        Description.
**                  tp          TCB pointer
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciTipConfigureTerminal(Tcb *tp)
    {
    /*
    ** map CCI device type to CCP device type
    */
    switch (tp->cciDeviceType >> 5)
        {
    default:
    case cciDtCONSOLE:
        tp->deviceType = DtCONSOLE;
        break;

    case cciDtCR:
        tp->deviceType = DtCR;
        break;

    case cciDtLP:
        tp->deviceType = DtLP;
        break;

    case cciDtCP:
        tp->deviceType = DtCP;
        break;

    case cciDtPR:
        tp->deviceType = DtPLOTTER;
        break;
        }

    /*
    ** set default terminal class based upon TIP type
    */
    switch (tp->tipType)
        {
    default:
    case TtASYNC:
        npuTipSetupTerminalClass(tp, Tc721);
        break;

    case TtHASP:
        npuTipSetupTerminalClass(tp, TcHPRE);
        if (tp->deviceType == DtCR)
            {
            tp->params.fvUBL = 1;
            }
        break;
        }

    tp->subTip   = 0;
    tp->streamId = tp->cciTerminalAddress;
    tp->codeSet  = 0;

#if DEBUG
    fprintf(cciLog, "Port %02x CN %02x TIP %s (%d) DT %s (%d) stream %d TC %d\n", tp->pcbp->claPort, tp->cn,
        cciTipTipTypeToStr(tp->tipType), tp->tipType, cciTipDevTypeToStr(tp->deviceType), tp->deviceType, tp->streamId, tp->params.fvTC);
#endif
    }

/*--------------------------------------------------------------------------
**  Purpose:        Find the TCB assigned to a terminal connection
**
**  Parameters:     Name        Description.
**                  cn          Terminal connection number
**
**  Returns:        pointer to TCB, or NULL if TCB not found.
**
**------------------------------------------------------------------------*/
Tcb *cciTipFindTcbForCN(u8 cn)
    {
    return &netDevice->tcbs[cn];
    }

/*
 **--------------------------------------------------------------------------
 **
 **  Private Functions
 **
 **--------------------------------------------------------------------------
 */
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
static char *cciTipDevTypeToStr(u8 devType)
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
static char *cciTipTipTypeToStr(u8 tipType)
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
