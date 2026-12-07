#ifndef CORA_TARGET_TRIPLE_H
#define CORA_TARGET_TRIPLE_H


namespace cora {

class TargetInfo {
public:
    virtual ~TargetInfo() = default;
    virtual unsigned pointerSize()  const = 0;
    virtual unsigned pointerAlign() const = 0;
    virtual unsigned stackAlign()   const = 0;
    virtual bool     isLittleEndian() const = 0;
};

class RegisterInfo {
public:
    virtual ~RegisterInfo() = default;
    virtual unsigned numRegClasses() const = 0;
    virtual const RegClass& getRegClass(unsigned id) const = 0;
    virtual unsigned getCalleeSavedRegs() const = 0;
};

class InstrInfo {
public:
    virtual ~InstrInfo() = default;
    virtual const InstrDesc& getInstrDesc(unsigned opcode) const = 0;
    virtual unsigned numOpcodes() const = 0;
};

class CallingConvInfo {
public:
    virtual ~CallingConvInfo() = default;
    virtual const CCDesc& getCCDesc(CallingConv::ID) const = 0;
};

class SubtargetInfo {
public:
    virtual ~SubtargetInfo() = default;
    virtual const RegisterInfo&    registerInfo()    const = 0;
    virtual const InstrInfo&       instrInfo()       const = 0;
    virtual const CallingConvInfo& callingConvInfo() const = 0;
    virtual bool hasFeature(std::string_view) const = 0;
};

} // namespace cora

#endif // CORA_TARGET_TRIPLE_H
