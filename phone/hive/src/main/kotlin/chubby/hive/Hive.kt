package chubby.hive

/** The rules of the Hive, checked by the same code as on the PCs. Everything throws a SecurityException if it isn't valid. */
internal object Hive {
    init { System.loadLibrary("chubby") }

    /** There is only one way to write a message down. PCs refuse every other, see parse_record in core/household.cpp. */
    external fun write(message: ByteArray): ByteArray
    /** The question to be let in by a PC, with an invitation. */
    external fun knock(invitation: ByteArray, pc: String): ByteArray
    /** The Hive after that PC said yes. */
    external fun join(invitation: ByteArray, pc: String, self: String, answer: ByteArray): ByteArray
    /** The question that keeps a PC and this phone up to date. The PC gets to know the name of the phone with it. */
    external fun question(hive: ByteArray, pc: String, name: ByteArray): ByteArray
    /** The Hive after its answer. */
    external fun meet(hive: ByteArray, pc: String, self: String, answer: ByteArray): ByteArray
    /** Member IDs, or null if only syncing the rules is allowed. */
    external fun members(hive: ByteArray): Array<String>?
}
