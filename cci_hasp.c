/*--------------------------------------------------------------------------
**
**  Copyright (c) 2026, Kevin Jordan
**
**  Name: cci_hasp.c
**
**  Description:
**      Perform emulation of the HASP TIP in an NPU consisting of a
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
static void cciHaspInitLog(void);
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
**  Purpose:        Process downline data from host for CCI
**
**                  This function maps a downline block formatted for CCI
**                  to one formatted for CCP.
**
**  Parameters:     Name        Description.
**                  tp          pointer to TCB
**                  bp          buffer with downline data message.
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciHaspMapDownlineData(Tcb *tp, NpuBuffer *bp)
    {
    u8  cciDbc;
    u8  ccpDbc;
    u8  *dp;
    int len;
    u8  *sp;

#if DEBUG
    cciHaspInitLog();
#endif

    cciDbc = bp->data[BlkOffDbc];

    if ((cciDbc & 0x80) == 0)
        {
        ccpDbc      = 0;
        bp->data[5] = ' ';
        len         = bp->numBytes - 8;
        memcpy(bp->data + 6, bp->data + 8, len);
        bp->data[len + 6] = ChrUS;
        bp->numBytes = (u16)(len + 7);
        }
    else
        {
        memcpy(bp->data + 5, bp->data + 8, bp->numBytes - 8);
        bp->numBytes -= 3;
        ccpDbc = DbcPRU;
        if ((bp->data[BlkOffBTBSN] & BlkMaskBT) == BtHTMSG)
            {
            if ((cciDbc & 0x40) != 0) // Banner block
                {
                //
                //  Copy the characters of the block (ordinarily, a job name only),
                //  insert a display code blank in column one, and append 0xff at
                //  the end to mark end of line.
                //
                dp    = bp->data + bp->numBytes;
                sp    = bp->data + bp->numBytes - 1;
                len   = bp->numBytes - 5;
                while (len-- > 0)
                    {
                    *dp-- = *sp--;
                    }
                *dp = 055; // display code blank
                while (bp->numBytes > 5 && bp->data[bp->numBytes] == 0)
                    {
                    bp->numBytes -= 1;
                    }
                bp->data[bp->numBytes + 1] = 0xff;
                bp->numBytes              += 2;
                ccpDbc                    |= DbcEOR;
                }
            else if ((cciDbc & 2) != 0)
                {
                ccpDbc |= DbcEOI;
                }
            else
                {
                ccpDbc |= DbcEOR;
                }
            }
        if ((cciDbc & 1) != 0)
            {
            ccpDbc |= DbcTransparent;
            }
        }
    bp->data[BlkOffDbc] = ccpDbc;
    }

/*--------------------------------------------------------------------------
**  Purpose:        Send upline data from terminal for a HASP stream
**
**                  This function maps an upstream block formatted for CCP
**                  to one formatted for CCI, and it then queues the block
**                  for transfer to INTERCOM.
**
**  Parameters:     Name        Description.
**                  tp          TCB pointer
**                  data        pointer to data buffer
**                  len         length of data in buffer
**                  blockType   block type to send
**                  dbc         CCP data block clarifier
**                  level       file level when dbc indicates EOR
**
**  Returns:        Nothing.
**
**------------------------------------------------------------------------*/
void cciHaspSendUplineData(Tcb *tp, u8 *data, int len, u8 blockType, u8 dbc, u8 level)
    {
    NpuBuffer *bp;
    u8        cciDbc;

    if ((dbc & DbcPRU) != 0)
        {
        cciDbc = 0x80;
        if ((dbc & DbcEOR) == 0)
            {
            level = 0;
            }
        if ((dbc & DbcEOI) != 0)
            {
            cciDbc |= 0x02;
            }
        }
    else
        {
        cciDbc = 0x03;
        level  = 0;
        len   -= 1; // discard <US> terminator
        }
    bp           = npuBipBufGet();
    bp->numBytes = (u16)len;
    memcpy(bp->data, data, bp->numBytes);
    bp->data[BlkOffBTBSN] = (u8)((tp->uplineBsn << BlkShiftBSN) | blockType);
    bp->data[BlkOffLvl]   = level;
    bp->data[BlkOffDbc]   = cciDbc;
    npuBipQueueAppend(bp, &tp->scbp->uplineQ);
    tp->uplineBsn = (tp->uplineBsn + 1) & Mask3;
    cciTipInputReset(tp);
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
static void cciHaspInitLog(void)
    {
    if (cciLog == NULL)
        {
        char fName[32];
        sprintf(fName, "%shasplog.txt", netDevice->name);
        cciLog = fopen(fName, "wt");
        if (cciLog == NULL)
            {
            perror(fName);
            exit(1);
            }
        }
    }
#endif

