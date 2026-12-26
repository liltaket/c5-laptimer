// A connection that this end closed first is remembered by lwIP for two
// minutes, and one that the computer opens from the same port meanwhile is
// never answered: lwIP acknowledges the old one, and ignores the reset that
// the computer answers with. The page then loses contact now and then for no
// reason. Nothing can come late over a cable, so a second is enough, for the
// last acknowledgement to be sent again.
#pragma once

namespace closedPorts {

// About once a second, after Network.begin(): lets go of those that ended
// more than a second ago. Does not wait.
void release();

}  // namespace closedPorts
