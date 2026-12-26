/*--------------------------------------------------------------------------
**
**  Copyright (c) 2003-2026, Tom Hunter, Paul Koning, Joachim Siebold,
**                           Kevin Jordan
**
**  Name: cci_async.c
**
**  Description:
**      Perform emulation of the ASYNC TIP in an NPU consisting of a
**      CDC 2550 HCP running CCI.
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
#define MaxIvtData    100
#define ChrBlank      0x20
#define ChrPercent    0x25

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
static void cciAsyncInitLog(void);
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
static u8 fcSingleSpace[] = "\r\n";
static u8 fcTripleSpace[] = "\r\n\n\n";
static u8 fcBol[]         = "\r";

static u8  netBEL[]  = { ChrBEL };
static u8  netLF[]   = { ChrLF };
static u8  netCR[]   = { ChrCR };
static u8  netCRLF[] = { ChrCR, ChrLF };
static u8  netBS[]   = { ChrBS, ChrBlank, ChrBS };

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
**  Purpose:        Process downline data from host for CCI
**
**  Parameters:     Name        Description.
**                  tp          pointer to TCB
**                  bp          buffer with downline data message.
**                  last        last buffer.
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciAsyncProcessDownlineData(Tcb *tp, NpuBuffer *bp, bool last)
    {
    u8  *blk;
    u8  dbc;
    u8  i;
    int len;

#if DEBUG
    cciAsyncInitLog();
#endif

    blk = bp->data + BlkOffData;
    len = bp->numBytes - BlkOffData;

    /*
    **  Extract Data Block Clarifier settings.
    */
    dbc  = *blk++;
    len -= 1;

    /*
    ** skip over the timestamp and level bytes
    */
    blk += 3;
    len -= 3;

    /*
    ** process CCI dbc
    */
    switch (dbc & 0x07)
        {
    case 0:
    case 2:
    case 3:
        npuNetSend(tp, fcSingleSpace, sizeof(fcSingleSpace) - 1);
        break;

    case 1:
        npuNetSend(tp, fcTripleSpace, sizeof(fcTripleSpace) - 1);
        break;

    case 4:
        npuNetSend(tp, fcBol, sizeof(fcBol) - 1);
        break;

    default:
        break;
        }

    /*
    ** remove parity bit
    */
    for (i = 0; i < len; i++)
        {
        blk[i] &= Mask7;
        }

    /*
    ** remove end of record
    */
    if (blk[len - 1] == ':')
        {
        len--;
        }
#if DEBUG
    fprintf(cciLog, "Send to terminal : ");
    for (int i = 0; i < len ; i++)
        {
        fprintf(cciLog, "%c", blk[i]);
        }
    fprintf(cciLog, "\n");
#endif

    /*
    **  Process data.
    */
    npuNetSend(tp, blk, len);

    /*
    **  Send acknowledgement upline.
    */
    npuNetQueueAck(tp, (u8)(bp->data[BlkOffBTBSN] & (BlkMaskBSN << BlkShiftBSN)));
    }

/*--------------------------------------------------------------------------
**  Purpose:        Process upline data from terminal for a CCI dumb terminal
**
**  Parameters:     Name        Description.
**                  tp          TCB pointer
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciAsyncProcessUplineNormal(Tcb *tp)
    {
    u8  ch;
    u8  *dp;
    u8  echoBuffer[1000];
    int echoLen;
    u8  *echoPtr;
    int len;
    Pcb *pcbp;

#if DEBUG
    cciAsyncInitLog();
#endif

    pcbp    = tp->pcbp;
    dp      = pcbp->inputData;
    len     = pcbp->inputCount;
    echoPtr = echoBuffer;

    /*
    **  Process input for CCI
    */
    tp->inBuf[BlkOffDbc] = 5;   // non-transparent data

    while (len--)
        {
        ch = *dp++ & Mask7;

        /*
        **  Ignore the following characters.
        */
        switch (ch)
            {
        case ChrNUL:
        case ChrLF:
        case ChrDEL:
            continue;
            }

        if (ch == tp->params.fvBS)
            {
            /*
            **  Process backspace.
            */
            if (tp->inBufPtr > tp->inBufStart)
                {
                tp->inBufPtr -= 1;
                npuNetSend(tp, netBS, sizeof(netBS));
                }
            else
                {
                /*
                **  Beep when trying to go past the start of line.
                */
                npuNetSend(tp, netBEL, 1);
                }

            continue;
            }

        /*
        **  Echo characters.
        */
        *echoPtr++ = ch;
        echoLen    = (int)(echoPtr - echoBuffer);
        if (echoLen)
            {
            npuNetSend(tp, echoBuffer, echoLen);
            echoPtr = echoBuffer;
            }

        if (ch == tp->params.fvEOL)
            {
            /*
            **  EOL entered - send the input upline.
            */
            cciTipSendMsg(tp, (int)(tp->inBufPtr - tp->inBuf));
#if DEBUG
            fprintf(cciLog, "Port %02x: send upline normal data for %.7s, size %ld\n",
                    pcbp->claPort, tp->termName, tp->inBufPtr - tp->inBuf);
#endif
            cciTipInputReset(tp);
            tp->lastOpWasInput = TRUE;

            /*
            **  Perform cursor positioning.
            */
            if (tp->dbcNoCursorPos)
                {
                tp->dbcNoCursorPos = FALSE;
                }
            else
                {
                if (tp->params.fvCursorPos)
                    {
                    switch (tp->params.fvEOLCursorPos)
                        {
                    case 0:
                        break;

                    case 1:
                        npuNetSend(tp, netCR, sizeof(netCR));
                        break;

                    case 2:
                        npuNetSend(tp, netLF, sizeof(netLF));
                        break;

                    case 3:
                        npuNetSend(tp, netCRLF, sizeof(netCRLF));
                        break;
                        }
                    }
                }

            continue;
            }

        if (ch == tp->params.fvBS)
            {
            /*
            **  Process backspace.
            */
            if (tp->inBufPtr > tp->inBufStart)
                {
                tp->inBufPtr -= 1;
                *echoPtr++    = ' ';
                *echoPtr++    = tp->params.fvBS;
                }
            else
                {
                /*
                **  Beep when trying to go past the start of line.
                */
                npuNetSend(tp, netBEL, 1);
                }

            continue;
            }

        /*
        **  Store the character for later transmission.
        */
        *tp->inBufPtr++ = ch;

        if (tp->inBufPtr - tp->inBufStart >= (tp->params.fvBlockFactor * MaxIvtData))
            {
            /*
            **  Send long lines.
            */
            cciTipSendMsg(tp, (int)(tp->inBufPtr - tp->inBuf));
#if DEBUG
            fprintf(cciLog, "Port %02x: send upline long normal data for %.7s, size %ld\n",
                    pcbp->claPort, tp->termName, tp->inBufPtr - tp->inBuf);
#endif
            cciTipInputReset(tp);
            }
        }
    }

#if DEBUG
/*--------------------------------------------------------------------------
**  Purpose:        Initialize the debug log
**
**  Parameters:     Name        Description.
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
static void cciAsyncInitLog(void)
    {
    if (cciLog == NULL)
        {
        char fName[32];
        sprintf(fName, "%sasynclog.txt", netDevice->name);
        cciLog = fopen(fName, "wt");
        if (cciLog == NULL)
            {
            perror(fName);
            exit(1);
            }
        }
    }
#endif

