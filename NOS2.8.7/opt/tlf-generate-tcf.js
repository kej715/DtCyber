#!/usr/bin/env node
//
// Generate the source for the TLF configuration file.
//

const DtCyber   = require("../../automation/DtCyber");
const fs        = require("fs");
const utilities = require("./utilities");

const dtc = new DtCyber();

const toHex = value => {
  return value < 16 ? `0${value.toString(16)}` : value.toString(16);
};

const customProps = utilities.getCustomProperties(dtc);
const mid         = utilities.getMachineId(dtc);
const topology    = utilities.getTlfTopology(dtc);

const nodeNames = Object.keys(topology).sort();

//
// Generate the source for the TLF configuration file
// and, possibly, an XEQFILE.
//
let tcfSource = [
  `TCFM${mid}.`
];
let xeqFile = [];

// Generate LIDS section
tcfSource = tcfSource.concat([
  "LIDS."
]);
for (const name of nodeNames) {
  let node = topology[name];
  tcfSource = tcfSource.concat([
    `${node.lid}=${node.hostType},${node.skipCount},${node.hflags}.`
  ]);
}

// Generate LINES section
tcfSource = tcfSource.concat([
  "LINES."
]);
let lineIndex = 1;
for (const name of nodeNames) {
  let node = topology[name];
  tcfSource = tcfSource.concat([
    `CO${toHex(node.netDevice.npuNode)}P${toHex(node.firstClaPort)}=${node.spoolerName},${node.remoteId},${node.password},,,,${node.lid}.`
  ]);
  if (node.spoolerName == "INTERCOM5") {
    xeqFile = xeqFile.concat([
      `LN${String(lineIndex).padStart(2, "0")}\n` +
      "ON\n" +
      "READ\n"
    ]);
  }
  lineIndex += 1;
}

tcfSource = tcfSource.concat([
  "END.",
  ""
]);

dtc.connect()
.then(() => dtc.expect([ {re:/Operator> $/} ]))
.then(() => dtc.attachPrinter("LP5xx_C12_E5"))
.then(() => {
  if (nodeNames.length > 0) {
    return dtc.say("Create/update TLF configuration file ...")
    .then(() => {
      let job = [
        "$COPYBR,INPUT,TCFSRC.",
        "$REPLACE,TCFSRC.",
        "$PERMIT,TCFSRC,INSTALL=W.",
        "$PURGE,XEQFILE/NA.",
      ];
      const options = {
        jobname:  "TCFSRC",
        username: "NETADMN",
        password: utilities.getPropertyValue(customProps, "PASSWORDS", "NETADMN", "NETADMN"),
        data:     tcfSource.join("\n")
      };
      if (xeqFile.length > 0) {
        job = job.concat([
          "$COPY,INPUT,XEQFILE.",
          "$SAVE,XEQFILE.",
          "$PERMIT,XEQFILE,INSTALL=W."
        ]);
        options.data += "~eor\n" + xeqFile.join("~eor\n");
      }
      return dtc.createJobWithOutput(12, 4, job, options);
    })
  }
  else {
    return dtc.say("Purge TLF configuration file ...")
    .then(() => dtc.dis("PURGE,TCFFILE/NA.", 25));
  }
})
.then(() => {
  process.exit(0);
})
.catch(err => {
  console.log(err);
  process.exit(1);
});
