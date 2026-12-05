#include <Cora/CodeGen/LLVMBackend.h>

#include <cctype>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cora::codegen
{
    namespace
    {
        [[nodiscard]] std::string sanitize(std::string value,
                                           std::string_view fallback)
        {
            if (value.empty())
                value = std::string(fallback);
            for (char &character : value)
            {
                const bool valid =
                    (character >= 'a' && character <= 'z') ||
                    (character >= 'A' && character <= 'Z') ||
                    (character >= '0' && character <= '9') || character == '_';
                if (!valid)
                    character = '_';
            }
            if (!value.empty() && value.front() >= '0' && value.front() <= '9')
                value.insert(value.begin(), '_');
            return value;
        }

        [[nodiscard]] std::string namedType(const cir::CIR &module,
                                            std::uint32_t index)
        {
            return index == cir::TNull ? std::string()
                                       : std::string(module.string(index));
        }

        [[nodiscard]] bool isFloatType(const cir::CIR &module,
                                       cir::TIndex type)
        {
            if (type == cir::TNull || type >= module.types.size())
                return false;
            const cir::TypeRefInfo &info = module.types[type];
            if (info.kind != cir::TypeRefKind::Named)
                return false;
            const std::string name = namedType(module, info.name);
            return name == "f32" || name == "f64";
        }

        [[nodiscard]] bool isUnsignedType(const cir::CIR &module,
                                          cir::TIndex type)
        {
            if (type == cir::TNull || type >= module.types.size())
                return false;
            const cir::TypeRefInfo &info = module.types[type];
            if (info.kind != cir::TypeRefKind::Named)
                return false;
            const std::string name = namedType(module, info.name);
            return name == "u8" || name == "u16" || name == "u32" ||
                   name == "u64" || name == "uint";
        }

        [[nodiscard]] bool isBoolType(const cir::CIR &module,
                                      cir::TIndex type)
        {
            if (type == cir::TNull || type >= module.types.size())
                return false;
            const cir::TypeRefInfo &info = module.types[type];
            if (info.kind != cir::TypeRefKind::Named)
                return false;
            return namedType(module, info.name) == "bool";
        }

        [[nodiscard]] std::string llvmType(const cir::CIR &module,
                                           cir::TIndex type)
        {
            if (type == cir::TNull || type >= module.types.size())
                return "i64";
            const cir::TypeRefInfo &info = module.types[type];
            switch (info.kind)
            {
            case cir::TypeRefKind::Named:
            {
                const std::string name = namedType(module, info.name);
                if (name == "void" || name == "none")
                    return "void";
                if (name == "bool")
                    return "i1";
                if (name == "char" || name == "u8" || name == "i8")
                    return "i8";
                if (name == "u16" || name == "i16")
                    return "i16";
                if (name == "u32" || name == "i32")
                    return "i32";
                if (name == "u64" || name == "i64" || name == "int" ||
                    name == "uint")
                    return "i64";
                if (name == "f32")
                    return "float";
                if (name == "f64")
                    return "double";
                if (name == "string" || name == "str")
                    return "ptr";
                if (name.size() == 1 && name[0] >= 'A' && name[0] <= 'Z')
                    return "i64";
                for (const cir::Body &body : module.bodies)
                {
                    if (!body.is_function && !body.is_type_alias &&
                        body.name == name)
                        return "%struct." + sanitize(name, "cora_type");
                }
                return "i64";
            }
            case cir::TypeRefKind::Pointer:
                return "ptr";
            case cir::TypeRefKind::Array:
                return "[" + std::to_string(info.length) + " x " +
                       llvmType(module, info.element) + "]";
            case cir::TypeRefKind::Function:
                return "ptr";
            }
            return "i64";
        }

        [[nodiscard]] std::uint32_t structFieldIndex(
            const cir::CIR &module, cir::TIndex type,
            std::string_view field_name)
        {
            if (type == cir::TNull || type >= module.types.size())
                return air::CfgNoValue;
            const cir::TypeRefInfo &type_info = module.types[type];
            if (type_info.kind != cir::TypeRefKind::Named)
                return air::CfgNoValue;
            const std::string_view name = module.string(type_info.name);
            for (const cir::Body &body : module.bodies)
            {
                if (body.is_function || body.is_type_alias ||
                    body.name != name)
                    continue;
                for (std::size_t index = 0; index < body.fields.size(); ++index)
                {
                    if (module.string(body.fields[index].name) == field_name)
                        return static_cast<std::uint32_t>(index);
                }
            }
            return air::CfgNoValue;
        }

        [[nodiscard]] std::string llvmReturnType(const cir::CIR &module,
                                                 cir::TIndex type)
        {
            return type == cir::TNull ? "void" : llvmType(module, type);
        }

        [[nodiscard]] std::string floatLiteral(double value)
        {
            std::ostringstream out;
            out << std::setprecision(17) << value;
            std::string text = out.str();
            if (text.find('.') == std::string::npos &&
                text.find('e') == std::string::npos &&
                text.find('E') == std::string::npos)
                text += ".0";
            return text;
        }

        [[nodiscard]] std::string binaryMnemonic(Token::Tag tag, bool is_float,
                                                 bool is_unsigned,
                                                 bool &comparison)
        {
            comparison = false;
            switch (tag)
            {
            case Token::Tag::T_PLUS:
                return is_float ? "fadd" : "add";
            case Token::Tag::T_MINUS:
                return is_float ? "fsub" : "sub";
            case Token::Tag::T_MUL:
                return is_float ? "fmul" : "mul";
            case Token::Tag::T_DIV:
                return is_float ? "fdiv" : (is_unsigned ? "udiv" : "sdiv");
            case Token::Tag::T_MOD:
                return is_float ? "frem" : (is_unsigned ? "urem" : "srem");
            case Token::Tag::T_BITAND:
                return "and";
            case Token::Tag::T_BITOR:
                return "or";
            case Token::Tag::T_XOR:
                return "xor";
            case Token::Tag::T_SHL:
                return "shl";
            case Token::Tag::T_SHR:
                return is_unsigned ? "lshr" : "ashr";
            case Token::Tag::T_EQ:
                comparison = true;
                return is_float ? "fcmp oeq" : "icmp eq";
            case Token::Tag::T_NEQ:
                comparison = true;
                return is_float ? "fcmp une" : "icmp ne";
            case Token::Tag::T_LT:
                comparison = true;
                return is_float ? "fcmp olt" : (is_unsigned ? "icmp ult" : "icmp slt");
            case Token::Tag::T_LTEQ:
                comparison = true;
                return is_float ? "fcmp ole" : (is_unsigned ? "icmp ule" : "icmp sle");
            case Token::Tag::T_GT:
                comparison = true;
                return is_float ? "fcmp ogt" : (is_unsigned ? "icmp ugt" : "icmp sgt");
            case Token::Tag::T_GTEQ:
                comparison = true;
                return is_float ? "fcmp oge" : (is_unsigned ? "icmp uge" : "icmp sge");
            case Token::Tag::T_ANDAND:
                return "and";
            case Token::Tag::T_OROR:
                return "or";
            default:
                return "add";
            }
        }
    } // namespace

    std::string LLVMBackend::generate(const cir::CIR &module,
                                      const air::CfgModule &cfg) const
    {
        std::vector<std::string> strings;
        std::unordered_map<std::string, std::size_t> string_indices;
        for (const air::CfgFunction &function : cfg.functions)
        {
            for (const air::CfgInstruction &instruction : function.instructions)
            {
                if (instruction.op != air::CfgOp::ConstString)
                    continue;
                const auto inserted = string_indices.emplace(
                    instruction.string_value, strings.size());
                if (inserted.second)
                    strings.push_back(instruction.string_value);
            }
        }

        std::ostringstream out;
        out << "; Generated by the Cora compiler from verified CFG AIR\n";
        if (!cfg.module_id.empty())
            out << "; module: " << cfg.module_id << "\n";
        out << "source_filename = \"cora\"\n\n";

        for (const cir::Body &body : module.bodies)
        {
            if (body.is_function || body.is_type_alias || body.fields.empty())
                continue;
            out << "%struct." << sanitize(body.name, "cora_type")
                << " = type { ";
            for (std::size_t index = 0; index < body.fields.size(); ++index)
            {
                if (index != 0)
                    out << ", ";
                out << llvmType(module, body.fields[index].type_ref);
            }
            out << " }\n";
        }
        for (std::size_t index = 0; index < strings.size(); ++index)
        {
            std::ostringstream encoded;
            encoded << std::uppercase << std::hex;
            for (const unsigned char character : strings[index])
                encoded << '\\' << std::setw(2) << std::setfill('0')
                        << static_cast<unsigned>(character);
            encoded << "\\00";
            out << "@.str." << index << " = private unnamed_addr constant ["
                << strings[index].size() + 1 << " x i8] c\""
                << encoded.str() << "\", align 1\n";
        }
        out << "\n";

        for (const cir::Body &body : module.bodies)
        {
            if (!body.is_function || !body.is_extern)
                continue;
            out << "declare " << llvmReturnType(module, body.return_type) << " @"
                << sanitize(body.name, "cora_function") << "(";
            for (std::size_t index = 0; index < body.params.size(); ++index)
            {
                if (index != 0)
                    out << ", ";
                out << llvmType(module, body.params[index].type_ref);
            }
            out << ")\n";
        }
        out << "\n";

        for (const air::CfgFunction &function : cfg.functions)
        {
            if (function.body < module.bodies.size() &&
                module.bodies[function.body].is_extern)
                continue;
            const std::string name =
                sanitize(function.name, "cora_function");
            const std::string result_type =
                llvmReturnType(module, function.return_type);

            out << "define " << result_type << " @" << name << "(";
            for (std::size_t index = 0; index < function.param_types.size();
                 ++index)
            {
                if (index != 0)
                    out << ", ";
                out << llvmType(module, function.param_types[index]) << " %v"
                    << (index + 1);
            }
            out << ") {\n";

            std::unordered_map<std::uint32_t, std::string> values;
            std::unordered_map<std::uint32_t, cir::TIndex> value_types;

            // Parameters are SSA values named after their position. The
            // builder allocates value ids starting at 1 in the same order, so
            // the first N ids correspond to the parameters.
            for (std::size_t index = 0; index < function.param_types.size();
                 ++index)
            {
                values[static_cast<std::uint32_t>(index + 1)] =
                    "%v" + std::to_string(index + 1);
                value_types[static_cast<std::uint32_t>(index + 1)] =
                    function.param_types[index];
            }

            for (const air::CfgBlock &block : function.blocks)
            {
                out << "bb" << block.id << ":\n";
                for (const std::uint32_t instruction_index : block.instructions)
                {
                    if (instruction_index >= function.instructions.size())
                        continue;
                    const air::CfgInstruction &instruction =
                        function.instructions[instruction_index];
                    const std::string value_name =
                        "%v" + std::to_string(instruction.result);

                    switch (instruction.op)
                    {
                    case air::CfgOp::Param:
                        break;
                    case air::CfgOp::ConstInt:
                        values[instruction.result] =
                            std::to_string(instruction.int_value);
                        value_types[instruction.result] = instruction.type;
                        break;
                    case air::CfgOp::ConstFloat:
                        values[instruction.result] =
                            floatLiteral(instruction.float_value);
                        value_types[instruction.result] = instruction.type;
                        break;
                    case air::CfgOp::ConstBool:
                        values[instruction.result] =
                            instruction.bool_value ? "true" : "false";
                        value_types[instruction.result] = instruction.type;
                        break;
                    case air::CfgOp::ConstString:
                    {
                        const std::size_t string_index =
                            string_indices.at(instruction.string_value);
                        const std::size_t string_size =
                            instruction.string_value.size() + 1;
                        out << "  " << value_name
                            << " = getelementptr inbounds [" << string_size
                            << " x i8], ptr @.str." << string_index
                            << ", i64 0, i64 0\n";
                        values[instruction.result] = value_name;
                        value_types[instruction.result] = instruction.type;
                        break;
                    }
                    case air::CfgOp::Unary:
                    {
                        const std::string operand =
                            values.count(instruction.lhs) != 0
                                ? values[instruction.lhs]
                                : "0";
                        const std::string type =
                            llvmType(module, instruction.type);
                        if (instruction.token_op == Token::Tag::T_NOT)
                        {
                            const auto found =
                                value_types.find(instruction.lhs);
                            const cir::TIndex operand_type =
                                found != value_types.end() ? found->second
                                                           : cir::TNull;
                            if (isBoolType(module, operand_type))
                            {
                                out << "  " << value_name << " = xor i1 "
                                    << operand << ", true\n";
                            }
                            else
                            {
                                out << "  " << value_name << " = icmp eq "
                                    << llvmType(module, operand_type) << " "
                                    << operand << ", 0\n";
                            }
                        }
                        else if (instruction.token_op == Token::Tag::T_BITNOT)
                        {
                            out << "  " << value_name << " = xor " << type
                                << " " << operand << ", -1\n";
                        }
                        else if (isFloatType(module, instruction.type))
                        {
                            out << "  " << value_name << " = fneg " << type
                                << " " << operand << "\n";
                        }
                        else
                        {
                            out << "  " << value_name << " = sub " << type
                                << " 0, " << operand << "\n";
                        }
                        values[instruction.result] = value_name;
                        value_types[instruction.result] = instruction.type;
                        break;
                    }
                    case air::CfgOp::Binary:
                    {
                        const std::string lhs =
                            values.count(instruction.lhs) != 0
                                ? values[instruction.lhs]
                                : "0";
                        const std::string rhs =
                            values.count(instruction.rhs) != 0
                                ? values[instruction.rhs]
                                : "0";
                        const bool floating =
                            isFloatType(module, instruction.type) ||
                            (instruction.lhs != air::CfgNoValue &&
                             value_types.count(instruction.lhs) != 0 &&
                             isFloatType(module,
                                         value_types[instruction.lhs]));
                        bool ignored = false;
                        const std::string mnemonic = binaryMnemonic(
                            instruction.token_op, floating,
                            isUnsignedType(module, instruction.type), ignored);
                        const std::string operand_type =
                            instruction.lhs != air::CfgNoValue &&
                                    value_types.count(instruction.lhs) != 0
                                ? llvmType(module,
                                           value_types[instruction.lhs])
                                : llvmType(module, instruction.type);
                        out << "  " << value_name << " = " << mnemonic << " "
                            << operand_type << " " << lhs << ", " << rhs
                            << "\n";
                        values[instruction.result] = value_name;
                        value_types[instruction.result] = instruction.type;
                        break;
                    }
                    case air::CfgOp::Call:
                    {
                        const std::string callee =
                            sanitize(instruction.callee, "cora_function");
                        out << "  ";
                        const std::string return_type =
                            llvmReturnType(module, instruction.type);
                        if (return_type != "void")
                            out << value_name << " = ";
                        out << "call " << return_type << " @" << callee << "(";
                        for (std::size_t index = 0;
                             index < instruction.args.size(); ++index)
                        {
                            if (index != 0)
                                out << ", ";
                            const std::uint32_t argument =
                                instruction.args[index];
                            const auto found = value_types.find(argument);
                            const cir::TIndex argument_type =
                                found != value_types.end() ? found->second
                                                           : cir::TNull;
                            out << llvmType(module, argument_type) << " "
                                << (values.count(argument) != 0
                                        ? values[argument]
                                        : "0");
                        }
                        out << ")\n";
                        if (return_type != "void")
                        {
                            values[instruction.result] = value_name;
                            value_types[instruction.result] = instruction.type;
                        }
                        break;
                    }
                    case air::CfgOp::StructInit:
                    {
                        const std::string type =
                            llvmType(module, instruction.type);
                        if (instruction.args.empty())
                        {
                            values[instruction.result] = "zeroinitializer";
                            value_types[instruction.result] = instruction.type;
                            break;
                        }
                        std::string aggregate = "zeroinitializer";
                        for (std::size_t index = 0;
                             index < instruction.args.size(); ++index)
                        {
                            const std::uint32_t argument =
                                instruction.args[index];
                            const auto found = value_types.find(argument);
                            const cir::TIndex argument_type =
                                found != value_types.end() ? found->second
                                                           : cir::TNull;
                            const std::string destination =
                                index + 1 == instruction.args.size()
                                    ? value_name
                                    : value_name + "." +
                                          std::to_string(index);
                            out << "  " << destination << " = insertvalue "
                                << type << " " << aggregate << ", "
                                << llvmType(module, argument_type) << " "
                                << (values.count(argument) != 0
                                        ? values[argument]
                                        : "0")
                                << ", " << index << "\n";
                            aggregate = destination;
                        }
                        values[instruction.result] = value_name;
                        value_types[instruction.result] = instruction.type;
                        break;
                    }
                    case air::CfgOp::FieldAccess:
                    {
                        const auto found = value_types.find(instruction.lhs);
                        const cir::TIndex aggregate_type =
                            found != value_types.end() ? found->second
                                                       : cir::TNull;
                        const std::uint32_t field_index = structFieldIndex(
                            module, aggregate_type, instruction.callee);
                        if (field_index == air::CfgNoValue)
                        {
                            values[instruction.result] = "0";
                            value_types[instruction.result] = instruction.type;
                            break;
                        }
                        out << "  " << value_name << " = extractvalue "
                            << llvmType(module, aggregate_type) << " "
                            << (values.count(instruction.lhs) != 0
                                    ? values[instruction.lhs]
                                    : "zeroinitializer")
                            << ", " << field_index << "\n";
                        values[instruction.result] = value_name;
                        value_types[instruction.result] = instruction.type;
                        break;
                    }
                    case air::CfgOp::Return:
                    {
                        const std::string return_type =
                            llvmReturnType(module, function.return_type);
                        if (return_type == "void" ||
                            instruction.lhs == air::CfgNoValue)
                        {
                            out << "  ret void\n";
                        }
                        else
                        {
                            out << "  ret " << return_type << " "
                                << (values.count(instruction.lhs) != 0
                                        ? values[instruction.lhs]
                                        : "0")
                                << "\n";
                        }
                        break;
                    }
                    case air::CfgOp::Branch:
                        out << "  br label %bb" << instruction.target << "\n";
                        break;
                    case air::CfgOp::CondBranch:
                    {
                        std::string condition =
                            values.count(instruction.lhs) != 0
                                ? values[instruction.lhs]
                                : "false";
                        const auto found = value_types.find(instruction.lhs);
                        if (found == value_types.end() ||
                            !isBoolType(module, found->second))
                        {
                            out << "  %cond" << instruction.lhs
                                << " = icmp ne i64 " << condition << ", 0\n";
                            condition = "%cond" +
                                        std::to_string(instruction.lhs);
                        }
                        out << "  br i1 " << condition << ", label %bb"
                            << instruction.true_block << ", label %bb"
                            << instruction.false_block << "\n";
                        break;
                    }
                    case air::CfgOp::Phi:
                    {
                        out << "  " << value_name << " = phi "
                            << llvmType(module, instruction.type);
                        for (std::size_t index = 0;
                             index < instruction.incoming.size(); ++index)
                        {
                            if (index != 0)
                                out << ",";
                            const auto &incoming = instruction.incoming[index];
                            out << " [ "
                                << (values.count(incoming.first) != 0
                                        ? values[incoming.first]
                                        : "0")
                                << ", %bb" << incoming.second << " ]";
                        }
                        out << "\n";
                        values[instruction.result] = value_name;
                        value_types[instruction.result] = instruction.type;
                        break;
                    }
                    case air::CfgOp::Invalid:
                        break;
                    }
                }
            }
            out << "}\n\n";
        }
        return out.str();
    }

} // namespace cora::codegen
