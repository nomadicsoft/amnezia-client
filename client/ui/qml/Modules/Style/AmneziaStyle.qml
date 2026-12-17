pragma Singleton

import QtQuick
import "../../Config"

QtObject {
    property QtObject color: QtObject {
        readonly property color transparent: 'transparent'

        readonly property color textPrimary: '#FAFAFA'
        readonly property color textSecondary: '#E4E4E7'
        readonly property color textTertiary: '#A1A1AA'
        readonly property color textQuaternary: '#86868F'
        readonly property color textInverted: '#09090B'
        readonly property color textAccent: accentLight
        readonly property color textInfoInverse: '#0369A1'
        readonly property color textStaticWhite: '#FFFFFF'

        readonly property color bgBase: GC.isAtmosVpn ? '#10111D' : '#101012'
        readonly property color bgSurface: GC.isAtmosVpn ? '#191B2C' : '#18181B'
        readonly property color bgSurfaceAlt: GC.isAtmosVpn ? '#22253A' : '#1F1F23'
        readonly property color bgSheet: GC.isAtmosVpn ? '#30334B' : '#313136'
        readonly property color bgPanel: GC.isAtmosVpn ? '#40445F' : '#3F3F46'
        readonly property color bgPanelAlt: GC.isAtmosVpn ? '#545975' : '#52525B'
        readonly property color bgOverlay: '#8009090B'
        readonly property color bgStateLayer: '#14FAFAFA'
        readonly property color bgStateLayerPressed: '#1AFAFAFA'
        readonly property color bgStateLayerAccent: GC.isAtmosVpn ? '#14B3AEFF' : '#14FDBA74'
        readonly property color bgSurfaceInverse: '#E4E4E7'
        readonly property color bgSurfaceInverseAlt: '#D4D4D8'
        readonly property color bgControlTrack: bgSurfaceAlt
        readonly property color bgField: bgSurfaceAlt
        readonly property color bgSelected: bgSurfaceAlt
        readonly property color bgAccentSubtle: GC.isAtmosVpn ? '#4D7655DF' : '#4DD97706'
        readonly property color bgStaticWhite: '#FFFFFF'

        readonly property color bgAction: GC.isAtmosVpn ? accentLight : '#E4E4E7'
        readonly property color bgActionHover: GC.isAtmosVpn ? '#C8C5FF' : '#D4D4D8'
        readonly property color bgActionPress: GC.isAtmosVpn ? '#9894EF' : '#A1A1AA'

        readonly property color borderFaint: bgSheet
        readonly property color borderSoft: bgPanel
        readonly property color borderMedium: bgPanelAlt
        readonly property color borderBold: '#A1A1AA'
        readonly property color borderEmphasis: '#E4E4E7'
        readonly property color borderAccent: accentLight
        readonly property color borderField: bgPanelAlt
        readonly property color borderFocus: GC.isAtmosVpn ? accentLight : '#E4E4E7'

        readonly property color accentLight: GC.isAtmosVpn ? '#B3AEFF' : '#FDBA74'
        readonly property color accentDefault: GC.isAtmosVpn ? '#4A6BFF' : '#F59E0B'
        readonly property color accentDark: GC.isAtmosVpn ? '#7655DF' : '#D97706'
        readonly property color accentDeep: GC.isAtmosVpn ? '#402E74' : '#78350F'

        readonly property color statusDestructive: '#F87171'
        readonly property color statusWarning: '#EAB308'
        readonly property color statusSuccess: '#4ADE80'

        readonly property color promoRecommendation: '#A78BFA'
        readonly property color promoUpdate: '#38BDF8'
        readonly property color promoOverlay: '#148B5CF6'
        readonly property color promoPink: '#DB2777'
        readonly property color promoPinkDeep: '#9D174D'

        readonly property color iconDefault: '#E4E4E7'
        readonly property color iconSecondary: '#A1A1AA'
        readonly property color iconTertiary: '#3F3F46'
        readonly property color iconInverted: '#09090B'

        readonly property color shadowLayer1: '#26000000'
        readonly property color shadowLayer2: '#4D000000'
        readonly property color shadowGlow: GC.isAtmosVpn ? '#A04CFF' : '#FBB751'
    }
}
